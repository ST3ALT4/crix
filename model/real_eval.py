#!/usr/bin/env python3
"""
real_eval.py

The hand-labelled programs (model/data/real_labels/): loading their labels and
tracing them with the C++ `crix-features` tool, so a model is tested on exactly
what the runtime computes. model/plan/evaluate.py does the scoring.

  python3 model/real_eval.py                       # (re)trace the labelled programs
  python3 model/real_eval.py --labels DIR --cache DIR    # or any label dir (generated programs)
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from typing import Dict, Tuple

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(SCRIPT_DIR)
LABEL_DIR = os.path.join(SCRIPT_DIR, "data", "real_labels")
CACHE_DIR = os.path.join(SCRIPT_DIR, "data", "leetcode", "data", "real", "features")


def tool_env() -> Dict[str, str]:
    env = dict(os.environ)
    home = os.path.expanduser("~")
    extra = [os.path.join(home, "go", "bin"), os.path.join(home, ".local", "bin"),
             os.path.join(home, ".cargo", "bin"), os.path.join(REPO, ".venv", "bin")]
    env["PATH"] = os.pathsep.join(extra + [env.get("PATH", "")])
    return env


def short_function(fn: str) -> str:
    """'insert(TreeNode*, int)' / 'main.main' / 'binary_tree::main' -> bare name."""
    fn = fn.split("(", 1)[0].split("[abi:", 1)[0]          # f[abi:cxx11](int): returns a std::string
    for sep in ("::", ".", ":"):
        fn = fn.rsplit(sep, 1)[-1]
    return fn.strip("<>")


def base_name(name: str) -> str:
    return name.split(" @ ", 1)[0]


def load_labels(label_dir: str = LABEL_DIR) -> Dict[str, dict]:
    out = {}
    for name in sorted(os.listdir(label_dir)):
        if name.endswith(".json"):
            with open(os.path.join(label_dir, name)) as f:
                out[name[:-5]] = json.load(f)
    return out


def language_of(prog: str) -> str:
    return {".c": "c", ".cpp": "cpp", ".rs": "rust", ".go": "go", ".py": "python"}.get(
        os.path.splitext(prog)[1], "other")


# ── Tracing ────────────────────────────────────────────────────────────────────

def _trace_one(src: str, out_jsonl: str, max_steps: int) -> Tuple[str, bool, str]:
    exe = os.path.join(REPO, "build", "crix-features")
    part = out_jsonl + ".part"   # whole or not there: --incremental trusts what is there
    try:
        with open(part, "w") as out:
            r = subprocess.run([exe, f"--max-steps={max_steps}", "--plan-inputs", "--values", src],
                               cwd=REPO,
                               env=tool_env(), stdout=out, stderr=subprocess.PIPE, text=True, timeout=600)
        if r.returncode == 0:
            os.replace(part, out_jsonl)
        else:
            os.remove(part)
        return src, r.returncode == 0, r.stderr.strip()[-200:]
    except subprocess.TimeoutExpired:
        os.remove(part)
        return src, False, "timeout"


def refresh(labels: Dict[str, dict], max_steps: int, jobs: int, cache_dir: str = CACHE_DIR,
            incremental: bool = False) -> None:
    """Traces every labeled program. incremental: keep the cache and trace only
    programs that have no .jsonl yet."""
    src_dir = os.path.join(cache_dir, "src")
    if not incremental:
        shutil.rmtree(cache_dir, ignore_errors=True)
    os.makedirs(src_dir, exist_ok=True)
    tasks = []
    for prog, lab in labels.items():
        out = os.path.join(cache_dir, prog + ".jsonl")
        if incremental and os.path.exists(out):
            continue
        src = os.path.join(src_dir, prog)
        shutil.copy(os.path.join(REPO, lab["source"]), src)
        tasks.append((src, out))
    with ThreadPoolExecutor(max_workers=jobs) as ex:
        for src, ok, err in ex.map(lambda t: _trace_one(t[0], t[1], max_steps), tasks):
            if not ok:
                print(f"  FAILED {src}: {err}", file=sys.stderr)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--incremental", action="store_true", help="only programs not traced yet")
    ap.add_argument("--max-steps", type=int, default=400)
    ap.add_argument("--jobs", type=int, default=6)
    ap.add_argument("--labels", default=LABEL_DIR)
    ap.add_argument("--cache", default=CACHE_DIR, help="where the traces are stored")
    args = ap.parse_args()
    refresh(load_labels(args.labels), args.max_steps, args.jobs, args.cache, args.incremental)


if __name__ == "__main__":
    main()
