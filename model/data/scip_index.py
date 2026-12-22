#!/usr/bin/env python3
"""
scip_index.py

Runs a language's SCIP indexer on one source file, for the offline labeller
(autolabel.py). CRIX itself takes its program graph from a live language server
(src/static/program_graph.cpp).

  C / C++ : scip-clang      (single-file compile_commands.json is generated)
  Rust    : rust-analyzer scip   (throwaway Cargo project)
  Go      : scip-go         (throwaway go module)
  Python  : scip-python

  python3 model/data/scip_index.py      # which indexers are installed
"""

import json
import os
import re
import shutil
import subprocess
import sys
from typing import Dict, List, Optional, Tuple

EXTRA_PATHS = [os.path.expanduser(p) for p in ("~/go/bin", "~/.local/bin", "~/.cargo/bin")]
VENV_BIN = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), ".venv", "bin")
os.environ["PATH"] = os.pathsep.join(EXTRA_PATHS + [VENV_BIN, os.environ.get("PATH", "")])

LANG_BY_EXT = {
    ".c": "c", ".h": "c",
    ".cpp": "cpp", ".cc": "cpp", ".cxx": "cpp", ".hpp": "cpp",
    ".rs": "rust", ".go": "go", ".py": "python",
}
INDEXER_BY_LANG = {"c": "scip-clang", "cpp": "scip-clang", "rust": "rust-analyzer",
                   "go": "scip-go", "python": "scip-python"}

# SCIP SymbolInformation.Kind -> LSP SymbolKind
LSP = dict(Module=2, Namespace=3, Package=4, Class=5, Method=6, Property=7, Field=8,
           Constructor=9, Enum=10, Interface=11, Function=12, Variable=13, Constant=14,
           Array=18, EnumMember=22, Struct=23)
SCIP_TO_LSP = {
    61: LSP["Variable"], 82: LSP["Variable"], 37: LSP["Variable"], 44: LSP["Variable"], 52: LSP["Variable"],
    15: LSP["Field"], 79: LSP["Field"], 77: LSP["Field"],
    41: LSP["Property"], 81: LSP["Property"],
    8: LSP["Constant"], 12: LSP["EnumMember"], 1: LSP["Array"],
    49: LSP["Struct"], 59: LSP["Struct"], 7: LSP["Class"], 75: LSP["Class"],
    21: LSP["Interface"], 53: LSP["Interface"], 42: LSP["Interface"], 11: LSP["Enum"],
    17: LSP["Function"], 9: LSP["Constructor"],
    26: LSP["Method"], 66: LSP["Method"], 67: LSP["Method"], 68: LSP["Method"], 69: LSP["Method"],
    70: LSP["Method"], 71: LSP["Method"], 74: LSP["Method"], 76: LSP["Method"], 80: LSP["Method"],
    18: LSP["Method"], 45: LSP["Method"], 72: LSP["Method"],
    29: LSP["Module"], 30: LSP["Namespace"], 35: LSP["Package"],
}


# ── SCIP JSON helpers ────────────────────────────────────────────────────────

def occurrence_range(occ: dict) -> Optional[Tuple[int, int, int, int]]:
    """(start_line, start_col, end_line, end_col), 0-based."""
    r = occ.get("range")
    if isinstance(r, list) and len(r) in (3, 4):
        return (r[0], r[1], r[0], r[2]) if len(r) == 3 else tuple(r)
    tr = occ.get("TypedRange") or {}
    if "SingleLineRange" in tr:
        s = tr["SingleLineRange"]
        return (s.get("line", 0), s.get("start_character", 0), s.get("line", 0), s.get("end_character", 0))
    if "MultiLineRange" in tr:
        m = tr["MultiLineRange"]
        return (m.get("start_line", 0), m.get("start_character", 0), m.get("end_line", 0), m.get("end_character", 0))
    return None


def enclosing_end_line(occ: dict) -> Optional[int]:
    r = occ.get("enclosing_range")
    if isinstance(r, list) and len(r) in (3, 4):
        return r[0] if len(r) == 3 else r[2]
    tr = occ.get("TypedEnclosingRange") or {}
    if "SingleLineRange" in tr:
        return tr["SingleLineRange"].get("line")
    if "MultiLineRange" in tr:
        return tr["MultiLineRange"].get("end_line")
    return None


def last_descriptor(symbol: str) -> Tuple[str, str, str]:
    """(name, suffix, owner_suffix) of the last SCIP descriptor.

    suffix: '#' type, '.' term, '()' method/function, '(param)' parameter, '/' namespace.
    """
    parts = symbol.split(" ", 4)
    desc = parts[4] if len(parts) == 5 else symbol
    tokens = re.findall(r"`[^`]*`[#./!:]|\([^)]*\)\.?|[^#./!:()`]+(?:\([^)]*\)\.|[#./!:])|\[[^\]]*\]", desc)
    if not tokens:
        return desc, "", ""

    def classify(tok: str) -> Tuple[str, str]:
        if tok.startswith("(") and not tok.endswith("."):
            return tok.strip("()"), "(param)"
        m = re.match(r"^(.*?)\([^)]*\)\.$", tok)
        if m:
            return m.group(1).strip("`"), "()"
        return tok[:-1].strip("`"), tok[-1]

    name, suffix = classify(tokens[-1])
    owner = classify(tokens[-2])[1] if len(tokens) > 1 else ""
    return name, suffix, owner


def lsp_kind_for(symbol: str, info: dict, lang: str) -> int:
    k = info.get("kind")
    if isinstance(k, int) and k in SCIP_TO_LSP:
        return SCIP_TO_LSP[k]
    if symbol.startswith("local"):
        return LSP["Variable"]
    _, suffix, owner = last_descriptor(symbol)
    if suffix == "#":
        return LSP["Class"] if lang == "python" else LSP["Struct"]
    if suffix == "()":
        return LSP["Method"] if owner == "#" else LSP["Function"]
    if suffix == "(param)":
        return LSP["Variable"]
    if suffix == ".":
        return LSP["Field"] if owner == "#" else LSP["Variable"]
    return 0


def block_end_line(lines: List[str], start: int, lang: str) -> int:
    """Last line of the body that starts at `start` (brace matching or indentation)."""
    if lang == "python":
        head = lines[start]
        indent = len(head) - len(head.lstrip())
        end = start
        for i in range(start + 1, len(lines)):
            stripped = lines[i].strip()
            if not stripped:
                continue
            if len(lines[i]) - len(lines[i].lstrip()) <= indent:
                break
            end = i
        return end
    depth, seen = 0, False
    for i in range(start, len(lines)):
        for ch in lines[i]:
            if ch == "{":
                depth += 1
                seen = True
            elif ch == "}":
                depth -= 1
                if seen and depth == 0:
                    return i
        if not seen and lines[i].rstrip().endswith(";"):
            return i  # declaration without a body
    return start


# ── Per-language indexing in a throwaway project ─────────────────────────────

def run(cmd: List[str], cwd: str, timeout: int = 300) -> bool:
    try:
        r = subprocess.run(cmd, cwd=cwd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=timeout)
    except (OSError, subprocess.TimeoutExpired) as e:
        print(f"    {cmd[0]} failed: {e}", file=sys.stderr)
        return False
    if r.returncode != 0:
        print(f"    {cmd[0]} exit {r.returncode}: {r.stderr.decode(errors='replace').strip()[-300:]}",
              file=sys.stderr)
    return r.returncode == 0


def index_file(src: str, lang: str, work: str) -> Optional[Tuple[dict, str]]:
    """Returns (scip json, relative path of the copied source) or None."""
    base = os.path.basename(src)
    if lang in ("c", "cpp"):
        shutil.copy(src, os.path.join(work, base))
        compiler = "clang++" if lang == "cpp" else "clang"
        with open(os.path.join(work, "compile_commands.json"), "w") as f:
            json.dump([{"directory": work, "file": base, "arguments": [compiler, "-g", "-c", base]}], f)
        ok, rel = run(["scip-clang", "--compdb-path=compile_commands.json"], work), base
    elif lang == "rust":
        os.makedirs(os.path.join(work, "src"))
        shutil.copy(src, os.path.join(work, "src", "main.rs"))
        with open(os.path.join(work, "Cargo.toml"), "w") as f:
            f.write('[package]\nname = "crixidx"\nversion = "0.1.0"\nedition = "2021"\n')
        ok, rel = run(["rust-analyzer", "scip", "."], work), "src/main.rs"
    elif lang == "go":
        shutil.copy(src, os.path.join(work, "main.go"))
        run(["go", "mod", "init", "crixidx"], work)
        ok, rel = run(["scip-go"], work), "main.go"
    elif lang == "python":
        shutil.copy(src, os.path.join(work, base))
        ok, rel = run(["scip-python", "index", ".", "--project-name", "crixidx",
                       "--project-version", "0"], work), base
    else:
        return None
    idx = os.path.join(work, "index.scip")
    if not ok or not os.path.exists(idx):
        return None
    r = subprocess.run(["scip", "print", "--json", idx], capture_output=True)
    if r.returncode != 0:
        return None
    return json.loads(r.stdout), rel


if __name__ == "__main__":
    for language, tool in INDEXER_BY_LANG.items():
        print(f"{language:7s} {tool:14s} {'ok' if shutil.which(tool) else 'MISSING'}")
    print(f"{'(all)':7s} {'scip':14s} {'ok' if shutil.which('scip') else 'MISSING'}")
