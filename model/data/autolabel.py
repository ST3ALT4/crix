#!/usr/bin/env python3
"""
autolabel.py

Proposes labels (labels.py, LABELING.md) for every variable
crix traces in a program, without a human:

  deterministic, from the program's SCIP index (via
     scip_index.py) and its trace:
       layout   debugger type text, trace structure features (self-referential
                fields, array dimensions) and how the code uses the variable
                (push/pop at one end, pop(0), heap index arithmetic)
       display  occurrence sites: subscript of X -> INDEX_MARKER (target X);
                two indices into X compared with each other, one rising and one
                falling -> RANGE_BOUND; a node handle reassigned while walking
                -> NODE_MARKER; accumulated / printed / returned -> WATCH;
                other structures -> STRUCTURE; the rest -> HIDE
       primary  first non-scalar parameter; otherwise the structure most
                markers point into
     Trace checks: an INDEX_MARKER must stay within its target's bounds
     (the target is the first array where it does), otherwise the label is
     marked uncertain.
     Scopes: closures, lambdas, comprehensions and module code are functions
     too; a variable they share with the function around them, or a caller's
     variable shown in a callee, has the one label of where it is declared.

Every label records its source: "lsp" (SCIP sites) or "trace".

  # agreement with the hand labels (default) or any other label dir
  python3 model/data/autolabel.py [--labels DIR] [--limit 100]
  # write proposed label files for a dir of stubs (leetcode/build_arena.py)
  python3 model/data/autolabel.py --labels DIR --out OUT
"""

import argparse
import collections
import json
import os
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ProcessPoolExecutor
from typing import Dict, List, Optional, Tuple

HERE = os.path.dirname(os.path.abspath(__file__))
MODEL = os.path.dirname(HERE)
REPO = os.path.dirname(MODEL)
sys.path.insert(0, HERE)
sys.path.insert(0, MODEL)

import scip_index as cs  # noqa: E402
from labels import MARKERS, lookup  # noqa: E402
from real_eval import base_name, language_of, short_function, tool_env  # noqa: E402

CACHE = os.path.join(HERE, "autolabel_cache")
FN_KINDS = {6, 9, 12}            # LSP Method, Constructor, Function
IDENT = re.compile(r"[A-Za-z_]\w*")

# ── Per-language type tables (debugger type text or declaration text) ─────────
TYPE_LAYOUT = [
    (re.compile(r"priority_queue|BinaryHeap|container/heap|\bheapq\b"), "HEAP"),
    (re.compile(r"(unordered_)?(map|set|multimap|multiset)\s*<|HashMap|HashSet|BTreeMap|BTreeSet|^dict\b|^set\b"
                r"|\bmap\[|defaultdict|Counter|frozenset|=\s*\{\s*\}\s*$|=\s*dict\(|=\s*set\("), "MAP_SET"),
    (re.compile(r"std::stack|\bstack\s*<"), "STACK"),
    (re.compile(r"std::queue|\bqueue\s*<|deque|VecDeque|list\.List"), "QUEUE"),
]
# a list / vector / text by the debugger's own word: the declaration line cannot say otherwise
PLAIN_TYPE = re.compile(r"^(list|tuple|str|int|float|bool)$|^(const\s+)?(std::)?vector<|^alloc::vec::Vec<|^\[\]|\[\d*\]$")
TEXT_OR_CODE = re.compile(r"\bSolution\b|\bstring\b|\bString\b|basic_string<|^&?str\b|\bstr$|unnamed class|std::function<|\bfunc\b"
                          r"|^function$|closure|lambda|_env\$|NoneType|iterator")
STRING = re.compile(r"^(const\s+)?(std::)?(basic_string<.*>|string)\s*&?$|^&?str$|\bString$|^(const\s+)?char\s*(\*|\[\d*\])$")
POINTER_ROWS = re.compile(r"\b(int|long|char|bool|double|float)\s*\*\s*(\*|\[\d*\])$")      # int **, int *[3]
NEST = r"\[(?:[^\[\]]|\[[^\[\]]*\])+\]"                 # [i], [a[i]]


# ── Inputs: trace (crix-features --values) and SCIP index ─────────────────────

def trace(src: str, out: str, max_steps: int = 400) -> bool:
    if os.path.exists(out) and os.path.getsize(out) > 0:
        return True
    exe = os.path.join(REPO, "build", "crix-features")
    part = out + ".part"      # whole or not there, also when this is interrupted
    try:
        with open(part, "w") as f:
            r = subprocess.run([exe, f"--max-steps={max_steps}", "--values", "--plan-inputs", src], cwd=REPO, env=tool_env(),
                               stdout=f, stderr=subprocess.DEVNULL, timeout=600)
        ok = r.returncode == 0
    except subprocess.TimeoutExpired:
        ok = False
    if ok:
        os.replace(part, out)
    else:
        os.remove(part)
    return ok


def scip_index(src: str, out: str) -> Optional[dict]:
    """{"fns": [[name, start, end]], "syms": {id: {name, kind, def, occ: [[line, sc, ec, roles]]}}}."""
    if os.path.exists(out):
        with open(out) as f:
            return json.load(f)
    lang = cs.LANG_BY_EXT.get(os.path.splitext(src)[1])
    with tempfile.TemporaryDirectory(prefix="crix-al-") as work:
        res = cs.index_file(os.path.abspath(src), lang, work)
    if res is None:
        return None
    scip, rel = res
    doc = next((d for d in scip.get("documents", []) if d.get("relative_path", "").endswith(rel)), None)
    if doc is None:
        return None
    with open(src, encoding="utf-8", errors="replace") as f:
        lines = f.read().splitlines()
    infos = {s["symbol"]: s for s in (doc.get("symbols") or []) if "symbol" in s}
    fns, syms = [], {}
    for occ in doc.get("occurrences") or []:
        sym, rng = occ.get("symbol", ""), cs.occurrence_range(occ)
        if not sym or rng is None:
            continue
        sl, sc, el, ec = rng
        text = lines[sl][sc:ec] if sl < len(lines) and sl == el else ""
        if not IDENT.fullmatch(text or ""):
            continue
        roles = occ.get("symbol_roles", 0)
        info = infos.get(sym, {})
        kind = cs.lsp_kind_for(sym, info, lang)
        s = syms.setdefault(sym, {"name": text, "kind": kind, "def": None, "occ": []})
        s["occ"].append([sl, sc, ec, roles])
        if roles & 1 and s["def"] is None:
            s["def"] = sl
            if kind in FN_KINDS:
                end = cs.enclosing_end_line(occ)
                end = end if end is not None and end > sl else cs.block_end_line(lines, sl, lang)
                fns.append([text, sl, end])
    data = {"fns": fns, "syms": syms}
    with open(out, "w") as f:
        json.dump(data, f)
    return data


# ── Text-site analysis ────────────────────────────────────────────────────────

CLOSE = {")": "(", "]": "[", "}": "{"}


NOT_ARRAYS = {"return", "in", "if", "else", "and", "or", "not", "yield", "auto", "print", "for", "is", "lambda"}    # return [x]


def subscript_owner(line: str, sc: int) -> Optional[str]:
    """X when the occurrence at sc is inside X[...] (also X[..][..])."""
    depth = collections.Counter()
    i = sc - 1
    while i >= 0:
        c = line[i]
        if c in CLOSE:
            depth[CLOSE[c]] += 1
        elif c in "([{":
            if depth[c]:
                depth[c] -= 1
            elif c == "[":
                j = i - 1
                while j >= 0 and line[j] == " ":
                    j -= 1
                while j >= 0 and line[j] == "]":          # dp[i][j]: skip the earlier group
                    d, j = 1, j - 1
                    while j >= 0 and d:
                        d += {"]": 1, "[": -1}.get(line[j], 0)
                        j -= 1
                m = re.search(r"([A-Za-z_]\w*)$", line[:j + 1])
                return m.group(1) if m and not re.search(r"(vec!|\]\w*)$", line[:j + 1]) \
                    and m.group(1) not in NOT_ARRAYS else None
            elif c == "{":
                return None
        i -= 1
    return None


def subscript_text(line: str, sc: int) -> str:
    """What stands between the brackets around the occurrence at sc."""
    a, depth = sc, 0
    while a > 0 and not (line[a - 1] == "[" and not depth):
        depth += (line[a - 1] == "]") - (line[a - 1] == "[")
        a -= 1
    b, depth = sc, 0
    while b < len(line) and not (line[b] == "]" and not depth):
        depth += (line[b] == "[") - (line[b] == "]")
        b += 1
    return line[a:b]


def declaration(line: str, sc: int) -> str:
    """The one parameter at sc, of a function's header line."""
    a = b = sc
    depth = 0
    while a > 0 and not (line[a - 1] in ",(" and not depth):
        depth += (line[a - 1] in ")]>") - (line[a - 1] in "([<")
        a -= 1
    depth = 0
    while b < len(line) and not (line[b] in ",)" and not depth):
        depth += (line[b] in "([<") - (line[b] in ")]>")
        b += 1
    return line[a:b]


def closures(steps: List[dict], fns: List[list], lines: List[str], lang: str) -> Tuple[List[list], Dict[str, str]]:
    """Functions without a name in the index that the trace stopped in: [name, first line, last line, column]
    of Go / Rust closures, and {name: enclosing function} of Python lambdas and comprehensions."""
    known, at = {f[0] for f in fns}, collections.defaultdict(set)
    for st in steps:
        fn = short_function(st["function"])
        if fn not in known:
            at[fn].add(st["line"] - 1)
    blocks = []
    rx = {"go": r"\bfunc\s*\(", "rust": r"(?:^|[=(,]|\bmove)\s*\|[^|]*\|"}.get(lang)
    for i, l in enumerate(lines) if rx else ():
        for m in re.finditer(rx, l):
            if lang == "go" and m.start() == 0:      # a method
                continue
            blocks.append((i, m.start(), cs.block_end_line(lines, i, lang) if "{" in l[m.end():] else i))
    found, inside = [], {}
    for fn, ls in at.items():
        fit = [b for b in blocks if b[0] <= min(ls) and max(ls) <= b[2]]
        if fit:
            b = max(fit)
            found.append([fn, b[0], b[2], b[1]])
        elif fn in ("genexpr", "lambda", "listcomp", "setcomp", "dictcomp"):
            around = {max((f for f in fns if f[1] <= l <= f[2]), key=lambda f: f[1], default=[""])[0] for l in ls}
            if len(around) == 1 and around != {""}:
                inside[fn] = around.pop()
    return found, inside


def call_callee(line: str, sc: int) -> Optional[str]:
    """f when the occurrence is a direct argument of f(...)."""
    depth = collections.Counter()
    i = sc - 1
    while i >= 0:
        c = line[i]
        if c in CLOSE:
            depth[CLOSE[c]] += 1
        elif c in "([{":
            if depth[c]:
                depth[c] -= 1
            elif c == "(":
                m = re.search(r"([A-Za-z_]\w*)\s*$", line[:i])
                return m.group(1) if m else None
            else:
                return None
        i -= 1
    return None


def site(line: str, sc: int, ec: int) -> dict:
    before, after = line[:sc], line[ec:]
    a = after.lstrip()
    write = bool(re.match(r"(\s*,\s*[A-Za-z_]\w*)*\s*(=(?!=)|\+=|-=|\*=|/=|%=|\+\+|--|:=|<<=|>>=|\|=|&=)", a)) \
        or bool(re.match(r":\s*[\w<>&\[\]\s]+=(?!=)", a)) or before.rstrip().endswith(("++", "--"))
    acc = bool(re.match(r"(\+=|-=|\*=|\|=|&=)(?!\s*1\b(?!\s+if\b))", a)) or bool(
        re.match(r"=\s*(max|min|std::max|std::min|math\.Max|math\.Min)\s*\(", a))
    method = re.match(r"\.\s*(\w+)\s*\(", a)
    rhs = re.match(r"(=(?!=)|:=)\s*(.*)$", a)
    rhs = rhs.group(2) if rhs else ""
    # walking: assigned from a field of a node (cur = cur->next, cur = x.left if .. else x.right)
    walk = bool(rhs) and bool(re.search(r"[A-Za-z_]\w*\s*(->|\.)\s*[A-Za-z_]\w*\b(?!\s*[(!])", rhs)) \
        and not re.match(r"\s*(len|size|sizeof|max|min)\b", rhs)
    ctor = bool(re.match(r"(new\s+\w+|&\s*[A-Z]\w*\s*\{|[A-Z]\w*\s*(\(|\{)|Box::new|\(struct \w+ \*\)\s*[cm]alloc)", rhs))
    printed = bool(re.search(r"\b(printf|println!?|print|Println|Printf|cout|fmt\.\w+|json\.Marshal)\b", before))
    returned = bool(re.search(r"\breturn\s*$", before)) and bool(re.match(r"(%.*|;)?$", a.rstrip()))
    sub_of = None if a.startswith("(") else subscript_owner(line, sc)
    callee = call_callee(line, sc)
    if sub_of is None and callee == "swap":          # a.swap(i, j)
        m = re.search(r"([A-Za-z_]\w*)\s*\.\s*swap\s*\([^()]*$", before)
        sub_of = m.group(1) if m else None
    whole = subscript_text(line, sc) if sub_of else ""
    return {"slice": bool(re.search(r"(?<!:):(?!:)|\.\.", whole)),
            "minus": bool(sub_of) and bool(re.search(r"[\w)\]]\s*-\s*$", before))              # a[i - k], not a[n - 1 - i]
            and not re.match(r"\s*(len\(|[\w.]+\.(size|len|length)\b|[nmNM]\b|\w*(size|Size|len)\b)", whole),
            "minuend": bool(sub_of) and bool(re.match(r"-\s*(?!b')[A-Za-z_]", a)),                    # a[n - i - 1]
            "plus": bool(sub_of) and bool(re.search(r"[\w)\]]\s*\+\s*$", before)),       # s[i : i + k]
            "char_key": bool(sub_of) and (bool(re.match(r"\s*-\s*b?'", after)) or before.endswith("ord(")),      # cnt[c - 'a']
            "tuple": before.rstrip().endswith(",") or a.startswith(","),
            "write": write, "acc": acc, "method": method.group(1) if method else None, "walk": walk,
            "ctor": ctor, "printed": printed, "returned": returned, "rhs": rhs,
            "sub_of": sub_of, "arg_of": callee,
            "subscripted": a.startswith("["), "assign_from": re.match(r"(=(?!=)|:=)\s*&?\s*([A-Za-z_]\w*)\s*;?\s*$", a)}


def comparisons(line: str) -> List[Tuple[str, str]]:
    return [(m.group(1), m.group(3)) for m in re.finditer(r"\b([A-Za-z_]\w*)\s*(<=|>=|<|>|!=)\s*([A-Za-z_]\w*)\b", line)
            if not re.match(r"\s*\w*\s*>", line[m.end():m.end() + 3] or "")]


# ── Labeller ──────────────────────────────────────────────────────────────────

def ivals(vals: List[str]) -> List[int]:
    out = []
    for v in vals:
        try:
            out.append(int(v))
        except ValueError:
            pass
    return out


def monotone(xs: List[int]) -> int:
    """+1 non-decreasing (and moves), -1 non-increasing, 0 constant or both.
    The first value is skipped when there are more: C locals hold garbage
    until they are initialized."""
    xs = xs[1:] if len(xs) > 2 else xs
    d = [b - a for a, b in zip(xs, xs[1:]) if b != a]
    if not d:
        return 0
    return 1 if all(x > 0 for x in d) else -1 if all(x < 0 for x in d) else 0


def value_type(value: str) -> str:
    """Go's adapter puts the type in front of the value: '[]int len: 7, ...',
    'map[int]int [...]', '*main.Node {...}'."""
    m = re.match(r"^(\*?(?:\[\d*\]|map\[[\w.*]+\])*\*?[A-Za-z_][\w.]*)\s+(len:|\[|\{)", value)
    return m.group(1) if m else ""


WRAPPERS = {"Option", "Box", "Rc", "Arc", "Weak", "RefCell", "Cell", "UnsafeCell", "Ref", "RefMut", "NonNull",
            "shared_ptr", "unique_ptr"}


def type_args(t: str) -> List[str]:
    """Top-level arguments of X<A, B>."""
    out, depth, a = [], 0, ""
    for c in t[t.find("<") + 1:t.rfind(">")] if "<" in t else "":
        depth += (c in "<([") - (c in ">)]")
        if c == "," and not depth:
            out.append(a)
            a = ""
        else:
            a += c
    return out + [a] if a else out


def norm_type(t: str) -> str:
    """Bare name of the type a handle points to: 'Option<Rc<RefCell<m::Node>>>', 'struct Node *' -> Node."""
    t = re.sub(r"\b(const|struct|mut|class)\b|[*&\s]", "", t)
    for _ in range(8):
        head = t.split("<", 1)[0].rsplit("::", 1)[-1]
        if head not in WRAPPERS or "<" not in t:
            break
        t = type_args(t)[0]
    return t.split("<", 1)[0].rsplit(".", 1)[-1].rsplit("::", 1)[-1]


def resolve_type(t: str) -> str:
    """What C++'s member types stand for: auto& [k, v], auto& x = v[i], auto& q = m[k]."""
    for _ in range(4):
        m = re.match(r"(?:const\s+)?(?:\w+::)*(\w+)<.*>\s*::(type|value_type|mapped_type)\s*&*$", t)
        if not m:
            break
        args = [a.strip() for a in type_args(t)]
        if m.group(1) == "tuple_element" and len(args) == 2:
            items, i = type_args(args[1]), int(re.match(r"\d+", args[0]).group())
            if i >= len(items):
                break
            t = items[i].strip()
        elif (m.group(1) == "__alloc_traits" or m.group(2) == "mapped_type") and len(args) > 1:
            t = args[1]
        else:
            break
    return t


def elem_type(t: str) -> str:
    """norm_type of what an array / vector / slice holds."""
    if re.match(r"(const\s+)?([a-z_]\w*::)*(vector|Vec|VecDeque|deque|array)<", t):
        return norm_type(type_args(t)[0])
    return norm_type(re.sub(r"\[\d*\]\s*$", "", t))


def struct_fields(lines: List[str], idx: Optional[dict], lang: str) -> Dict[str, Tuple[int, int]]:
    """Self-typed fields of each struct/class in the source: (single links, lists of self)."""
    out = {}
    for s in (idx or {}).get("syms", {}).values():
        if s["kind"] not in (5, 23) or s["def"] is None:
            continue
        T, a = s["name"], s["def"]
        b = cs.block_end_line(lines, a, lang)
        single = lst = 0
        for l in lines[a + 1:b + 1]:
            if not re.search(rf"\b{re.escape(T)}\b", l) or re.search(r"\b(fn|def|func|return)\b|\(", l):
                continue
            if re.search(rf"(Vec<|\[\]\s*\*?|vector<|list\[|List\[)\s*(Box<)?\*?\s*{T}\b"
                         rf"|\b{T}\s*\*+\s*\w+\s*\[", l):
                lst += 1
            else:
                single += 1 + (l.split(T)[0].count(",") if lang == "go" else 0)
        if lang == "python":            # untyped fields: how instances of T are stored in them
            src = "\n".join(lines)
            for f in set(re.findall(r"self\.(\w+)\s*=", "\n".join(lines[a + 1:b + 1]))):
                if re.search(rf"\.{f}\.append\(\s*{T}\(|\.{f}\s*=\s*\[\s*{T}\(", src):
                    lst += 1
                elif re.search(rf"\.{f}\s*=\s*{T}\(", src):
                    single += 1
        out[T] = (single, lst)
    return out


def shape_feats(s: str) -> Dict[str, str]:
    return dict(t.partition(":")[::2] for t in s.split())


NODE_OF = 8             # plan_features.h REL_NODE_OF
CAT_INNER = 11          # plan_features.h
OUTSIDE_MAX = 0.2       # share of steps an index may be out of bounds (unset locals, a name used by two loops)
NODE_OF_MIN = 0.5       # share of a handle's nodes that must belong to its structure


def node_relations(functions: List[dict]) -> Dict[Tuple[str, str], Dict[str, float]]:
    """{(fn, handle): {structure: share of the handle's nodes that belong to it}}, over
    the whole trace; structures may be variables of fn's callers."""
    out: Dict[Tuple[str, str], Dict[str, float]] = collections.defaultdict(dict)
    for f in functions:
        fn, names = short_function(f["function"]), [base_name(n) for n in f["names"]]
        for rel, a, b, w in f["rels"]:
            if rel == NODE_OF and names[a] != names[b]:
                d = out[(fn, names[a])]
                d[names[b]] = max(d.get(names[b], 0.0), w)
    return out


def label_program(src: str, steps: List[dict], idx: Optional[dict],
                  functions: List[dict]) -> Tuple[Dict[str, dict], Dict[str, List[str]]]:
    with open(src, encoding="utf-8", errors="replace") as f:
        lines = f.read().splitlines()
    lang = language_of(src)
    fns = sorted(idx["fns"], key=lambda f: f[1]) if idx else []
    fn_names = {f[0] for f in fns}
    GLOBAL = "module" if lang == "python" else "<global>"     # the name the trace gives module-level code
    anon, parent = closures(steps, fns, lines, lang) if fns else ([], {})
    fns = sorted([f + [-1] for f in fns] + anon, key=lambda f: (f[1], f[3]))
    for name, a, b, c in fns:
        around = [f for f in fns if f[0] != name and (f[1], f[3]) < (a, c) and b <= f[2]]
        if around:
            parent.setdefault(name, around[-1][0])

    def fn_at(line: int, col: int = 10 ** 6) -> Optional[str]:
        best = None
        for name, a, b, c in fns:
            if a <= line <= b and (line > a or col > c):
                best = name
        return best

    # SCIP symbols per (function, name); parameters = defined on the function's first line
    by_key: Dict[Tuple[str, str], List[dict]] = collections.defaultdict(list)
    params: Dict[str, List[str]] = collections.defaultdict(list)
    fn_start = {f[0]: f[1] for f in fns}
    for s in (idx or {}).get("syms", {}).values():
        if s["def"] is None or s["kind"] in FN_KINDS:
            continue
        col = next((o[1] for o in s["occ"] if o[0] == s["def"] and o[3] & 1), 10 ** 6)
        if lang == "python" and lines[s["def"]][:col].endswith("."):
            continue                                  # self.val is not the variable val
        fn = fn_at(s["def"], col) or GLOBAL
        by_key[(fn, s["name"])].append(s)
        if fn in fn_start and s["def"] == fn_start[fn] and s["name"] not in params[fn]:
            params[fn].append(s["name"])

    # Trace summary per (function, base name)
    tr: Dict[Tuple[str, str], dict] = {}
    for st in steps:
        fn = short_function(st["function"])
        names = {base_name(v["name"]): v for v in st["vars"]}
        for v in st["vars"]:
            k = (fn, base_name(v["name"]))
            t = tr.setdefault(k, {"kinds": collections.Counter(), "types": collections.Counter(), "vals": [],
                                  "selfref": 0, "dim": 0, "cycle": 0, "steps": []})
            f = shape_feats(v.get("shape") or v.get("topo", ""))
            t["kinds"][f.get("kind", "")] += 1
            t["selfref"] = max(t["selfref"], int(f.get("self_ref_fields", "0") or 0))
            t["dim"] = max(t["dim"], int(f.get("array_dim", "0") or 0))
            t["cycle"] = max(t["cycle"], int(f.get("has_cycle", "0") or 0))
            typ = resolve_type(v.get("type", "")) or value_type(v.get("value", ""))
            if typ:
                t["types"][typ] += 1
            if not t["vals"] or t["vals"][-1] != v.get("value", ""):
                t["vals"].append(v.get("value", ""))
            t["steps"].append(names)
    for t in tr.values():
        t["type"] = t["types"].most_common(1)[0][0] if t["types"] else ""
        kinds = [k for k, _ in t["kinds"].most_common() if k != "PRIMITIVE"] or ["PRIMITIVE"]
        if kinds[0] == "STRUCT" and PLAIN_TYPE.search(t["type"]) and re.search(r"[<\[]|^list$", t["type"]):       # a list the debugger failed to read
            kinds[0], t["selfref"], t["cycle"] = "ARRAY", 0, 0
        if kinds[0] == "STRUCT" and re.match(r"(const\s+)?(unsigned\s+)?(int|long|long long|char|bool|double|float)\s*&*$", t["type"]):
            kinds[0] = "PRIMITIVE"
        # an array of pointers: the trace calls it a pointer
        t["kind"] = "ARRAY" if kinds[0] == "POINTER" and re.search(r"\*\s*\[\d+\]$", t["type"]) else kinds[0]
    # self-referential types: a type whose values ever showed self-referencing fields
    type_selfref: Dict[str, int] = collections.Counter()
    PRIMS = {"int", "long", "short", "char", "float", "double", "bool", "unsignedlong", "unsignedint", "size_t",
             "i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "usize", "isize", "f32", "f64", "str", "string",
             "String", "std::string", "void", "NoneType", "uint", "int64", "int32", "float64", "byte", "rune", ""}
    type_cycle: Dict[str, int] = collections.Counter()
    for t in tr.values():
        nt = elem_type(t["type"])
        type_cycle[nt] = max(type_cycle[nt], t["cycle"])
        if t["selfref"] and norm_type(t["type"]) not in PRIMS:
            type_selfref[norm_type(t["type"])] = max(type_selfref[norm_type(t["type"])], t["selfref"])
    fields = struct_fields(lines, idx, lang)
    # node types stored in an array / slice / vector by the program: graph vertices
    graph_types = {elem_type(t["type"]) for t in tr.values()
                   if t["kind"] == "ARRAY" and re.search(r"\[\d*\]$|^\[\]", t["type"])}
    graph_types |= {m for l in lines for m in re.findall(r"\b([A-Z]\w*)\s+\w+\s*\[\s*\d+\s*\]\s*;", l)}

    doubly_linked = set()
    for s in (idx or {}).get("syms", {}).values():
        if s["kind"] in (5, 23) and s["def"] is not None:
            body = " ".join(lines[s["def"]:cs.block_end_line(lines, s["def"], lang) + 1]).lower()
            if re.search(r"\bprev\w*", body) and re.search(r"\bnext\b|\bnxt\b", body):
                doubly_linked.add(s["name"])

    def node_layout(T: str) -> Optional[Tuple[str, bool]]:
        """Layout of a node type from its self-typed fields (source), else the trace."""
        if T in PRIMS:
            return None
        single, lst = fields.get(T, (0, 0))
        if lst:
            return ("GRAPH" if T in graph_types else "NARY_TREE"), False
        if lang == "python":         # only fields assigned a new node are seen in the source
            single = max(single, type_selfref.get(T, 0)) if single else 0
        if single == 1 or (single == 2 and T in doubly_linked):
            return "LINKED_LIST", False
        if single == 2:
            return "BINARY_TREE", False
        if single > 2:
            return "GRAPH", True
        sr = type_selfref.get(T, 0)
        if sr:
            return ({1: "LINKED_LIST", 2: "BINARY_TREE"}.get(sr, "NARY_TREE"), sr > 2)
        return None

    def scope_of(fn, name) -> Optional[str]:
        """The function whose variable `name` is inside fn: fn, one around it, or the module."""
        f = fn
        while f:
            if by_key.get((f, name)):
                return f
            f = parent.get(f)
        return GLOBAL if by_key.get((GLOBAL, name)) else None

    # `for w in adj[u]`: w is an element (Go: the second variable; the first is a position)
    EACH = r"\bfor\s+\w+\s*,\s*(\w+)\s*:=\s*range\s*" if lang == "go" else r"\bfor\b[^=]*?\b(\w+)\b\s*(?::|in)\s*&?\s*"

    sites: Dict[Tuple[str, str], List[dict]] = {}
    for (fn, name) in tr:
        out, home = [], scope_of(fn, name)
        for s in by_key.get((home, name), []):
            for l, sc, ec, roles in s["occ"]:
                if l < len(lines) and (home != GLOBAL or fn == GLOBAL or fn_at(l) == fn):
                    d = site(lines[l], sc, ec)
                    if roles & 1 and l == fn_start.get(home):
                        d["arg_of"] = None            # a parameter in the header is no argument of a call,
                        d["write"] = False            # and its default value no assignment
                    if roles & 1:
                        d["subscripted"] = False      # char s[] = "..."
                    if lang == "rust" and lines[l].strip() == name:
                        d["returned"] = True          # the last expression of a function
                    d["line"] = l
                    out.append(d)
        sites[(fn, name)] = out

    node_of = node_relations(functions)
    inner_indices: Dict[Tuple[str, str], int] = {}      # worst CAT_INNER over the snapshots where it applies
    for f in functions:
        V, n_cat = f["V"], len(f["cat"]) // max(1, f["S"] * f["V"])
        for i, n in enumerate(f["names"]):
            cs_ = [f["cat"][(s * V + i) * n_cat + CAT_INNER] for s in range(f["S"])]
            inner_indices[(short_function(f["function"]), base_name(n))] = min([c for c in cs_ if c], default=0)
    declared_in = {(short_function(f["function"]), base_name(n)): short_function(d)
                   for f in functions for n, d in zip(f["names"], f["decl"])}

    def source_fn(fn, name) -> Optional[str]:
        """The other function that declares `name`: a caller whose frame is shown with fn's, or one around fn."""
        home, d = scope_of(fn, name), declared_in.get((fn, name), fn)
        if home == fn:
            return None
        for f in (d, home):
            if f and f != fn and (f, name) in tr:
                return f
        return None

    def own(fn, name) -> bool:
        return source_fn(fn, name) is None

    def copy_shared_labels():
        """A variable has one label, that of the function that declares it, wherever crix shows it."""
        for (fn, name) in tr:
            f, seen = fn, set()
            while f not in seen:
                seen.add(f)
                f = source_fn(f, name) or f
            if f != fn:
                labels[f"{fn}::{name}"] = dict(labels[f"{f}::{name}"])

    def constructor(fn) -> bool:
        return fn == "__init__" or fn in fields

    labels: Dict[str, dict] = {}
    NODE_LAYOUTS = ("LINKED_LIST", "BINARY_TREE", "NARY_TREE", "GRAPH")

    def layout_of(k) -> Tuple[str, bool, str]:
        t = tr[k]
        typ = t["type"]
        decls = [declaration(lines[l], sc) if l == fn_start.get(k[0]) else lines[l] for s in by_key.get(k, [])
                 for l, sc, _, roles in s["occ"] if roles & 1 and l < len(lines)]
        decl = " ".join(decls)
        if re.match(r"[^<]*iterator|(const\s+)?std::(pair|tuple)<", typ) or re.search(r"::(const_|reverse_)*iterator\s*&?$", typ) \
                or k[1] == ".0" or re.search(rf"\b{re.escape(k[1])}\s*,\s*\w+\s*:?=\s*json\.Marshal\(", decl):
            return "SCALAR", False, "trace"           # a position in a container, a small tuple, printed text
        if lang in ("c", "cpp") and re.search(rf"\b(int|long|bool|char|double|size_t)\s+{re.escape(k[1])}\s*(=|;|,)", decl):
            return "SCALAR", False, "lsp"             # the trace also saw a caller's variable of this name
        ss = sites.get(k, [])
        texts = [(typ, "trace")]
        if t["kind"] != "PRIMITIVE" and not PLAIN_TYPE.search(typ):
            texts.append((decl, "lsp"))
        for text, src_ in texts:                      # the outermost container: map<int, queue<int>> is a map
            hits = [(m.start(), lay) for rx, lay in TYPE_LAYOUT for m in [rx.search(text)] if m]
            if hits:
                return min(hits)[1], False, src_
        meths = collections.Counter(d["method"] for d in ss if d["method"])
        if any(re.search(rf"\bheap(push|pop|ify|pushpop|replace)\(\s*{re.escape(k[1])}\b", lines[d["line"]]) for d in ss):
            return "HEAP", False, "lsp"
        kind = t["kind"]
        subscripted = any(d["subscripted"] for d in ss)
        if kind == "PRIMITIVE" and re.search(r"\*|\b(Ref|RefMut)<", typ) and node_layout(norm_type(typ)):
            kind = t["kind"] = "POINTER"          # a node pointer that stayed NULL
        if kind in ("POINTER", "STRUCT") and not subscripted:
            nl = node_layout(norm_type(typ))
            if nl is None and t["selfref"] and not PLAIN_TYPE.search(typ):
                nl = ({1: "LINKED_LIST", 2: "BINARY_TREE"}.get(t["selfref"], "NARY_TREE"), t["selfref"] > 2)
            if nl:
                return nl[0], nl[1], "lsp" if norm_type(typ) in fields else "trace"
        if re.match(r"(const\s+)?char\s*(\[\d*\]|\*)$", typ) and not subscripted:
            return "SCALAR", False, "lsp"             # text
        if POINTER_ROWS.search(typ) and any(re.search(rf"\b{re.escape(k[1])}\s*{NEST}\s*\[", lines[d["line"]]) for d in ss):
            return "GRID", False, "lsp"               # int **a read as a[i][j]
        if kind == "ARRAY" or subscripted or re.search(r"\[|vector|list|Vec|slice", typ):
            if t["dim"] >= 2 or re.search(r"\]\s*\[|\[\]\s*\[\]|Vec<(alloc::vec::)?Vec|vector<(std::)?vector|list\[list", typ):
                ragged = re.search(r"Vec<(alloc::vec::)?Vec|vector<(std::)?vector|\[\]\[\]|^list", typ)
                nm = re.escape(k[1])
                hashed = {n2 for (f2, n2), xs in sites.items() if f2 == k[0]
                          and any(d["sub_of"] == k[1] for d in xs) and any(d["write"] and "%" in d["rhs"] for d in xs)}
                if ragged and hashed and not any(re.search(rf"\b{nm}\s*\[[^\]]*\]\s*\[", lines[d["line"]]) for d in ss):
                    return "MAP_SET", False, "lsp"    # buckets picked by a hash
                twice = any(re.search(rf"\b{nm}\s*{NEST}\s*\[", lines[d["line"]]) for d in ss)
                table = twice and k[1] in params.get(k[0], [])       # handed in and read as a[i][j]
                # literal adjacency list: inner values index the outer list, and a loop over
                # one row uses them as vertices
                m = [re.search(rf"{EACH}{nm}\s*\[", lines[d["line"]]) for d in ss]
                walked = any(x["sub_of"] or x["arg_of"] for v in m if v
                             for f2 in (k[0], *(c for c in parent if parent[c] == k[0])) for x in sites.get((f2, v.group(1)), []))
                if inner_indices.get(k, 0) >= 2 and not table and walked:
                    return "GRAPH", False, "lsp"
                rows_of_other = inner_indices.get(k, 0) == 1 and not walked or re.search(r"string|String|str\b|char", typ)   # no vertices
                if ragged and not table and not rows_of_other and any(re.search(rf"\b{nm}\s*{NEST}\s*(\.\s*(push|push_back|append|add|emplace_back)\s*\("
                                            rf"|=\s*append\(\s*{nm}\s*\[)", lines[d["line"]]) for d in ss):
                    return "GRAPH", False, "lsp"      # rows grown one edge at a time: adjacency list
                # in doubt only when its rows could be lists of neighbours
                return "GRID", bool(ragged) and inner_indices.get(k, 0) >= 2 and not twice, "trace"
            line_of = lambda d: lines[d["line"]]
            if meths.get("popleft") or any(re.search(r"\.pop\(0\)|pop_front|remove\(0\)|=\s*\w+\[1:\]", line_of(d))
                                           for d in ss):
                return "QUEUE", False, "lsp"
            if (meths.get("pop") or meths.get("pop_back") or any(re.search(r"\[:\s*len\(\w+\)\s*-\s*1\s*\]",
                                                                           line_of(d)) for d in ss)) \
                    and (meths.get("append") or meths.get("push") or meths.get("push_back")
                         or any(d["arg_of"] == "append" for d in ss)):
                return "STACK", False, "lsp"
            if any(re.search(r"\[\s*\(?\s*(2\s*\*\s*\w+\s*\+\s*[12]|\(\s*\w+\s*-\s*1\s*\)\s*/{1,2}\s*2)",
                             lines[ix["line"]]) for (f2, n2), xs in sites.items() if f2 == k[0] for ix in xs
                   if ix["sub_of"] == k[1]):
                return "HEAP", False, "lsp"
            elem = node_layout(elem_type(typ))
            if elem:                                 # array of nodes / node pointers
                if elem[0] == "LINKED_LIST":
                    hashed = any(re.search(rf"\b{re.escape(k[1])}\s*\[[^\]]*(%|hash)", line_of(d), re.I) for d in ss) or any(
                        d["sub_of"] == k[1] and any(x["write"] and re.search(r"%|hash", x["rhs"], re.I) for x in xs)
                        for (f2, _), xs in sites.items() if f2 == k[0] for d in xs)
                    return ("MAP_SET" if hashed else "ARRAY"), not hashed, "lsp"     # chains of a hash table, or lists
                if elem[0] == "BINARY_TREE":
                    return "ARRAY", False, "lsp"     # a level or a worklist of tree nodes
                return "GRAPH", elem[0] != "GRAPH", "lsp"
            return "ARRAY", False, "trace"
        if kind == "PRIMITIVE":
            return "SCALAR", False, "trace"
        # text, functions and the empty Solution object have no structure to miss; other objects might
        return "SCALAR", not TEXT_OR_CODE.search(typ) and not k[1].startswith("_result"), "trace"

    for k in tr:
        lay, unc, src_ = layout_of(k)
        labels[f"{k[0]}::{k[1]}"] = {"layout": lay, "uncertain": unc, "source": src_}
    copy_shared_labels()

    def lab(fn, name):
        return labels.get(f"{fn}::{name}")

    # a C pointer only handed on to a function that indexes it: an array here too
    def passed_to(fn, name):
        """(callee, parameter) for every call where `name` is a whole argument."""
        for d in sites.get((fn, name), []):
            m = re.search(rf"\b{re.escape(d['arg_of'])}\s*\((.*)\)", lines[d["line"]]) if d["arg_of"] in fn_start else None
            args = [a.strip(" &") for a in m.group(1).split(",")] if m else []
            ps = params.get(d["arg_of"], [])
            if name in args and args.index(name) < len(ps):
                yield d["arg_of"], ps[args.index(name)]

    for _ in range(3):
        for (fn, name), t in tr.items():
            L = lab(fn, name)
            if L["layout"] == "SCALAR" and "*" in t["type"] and norm_type(t["type"]) in PRIMS and any(
                    (lab(f2, p2) or {}).get("layout") in ("ARRAY", "STACK", "HEAP") for f2, p2 in passed_to(fn, name)):
                L.update(layout="ARRAY", source="lsp")
                L.pop("uncertain", None)
            if L["layout"] == "SCALAR" and (STRING.search(t["type"]) or t["vals"] and t["vals"][-1][:1] in ("'", '"')) and any(
                    (lab(f2, p2) or {}).get("layout") == "ARRAY" for f2, p2 in passed_to(fn, name)):
                L.update(layout="ARRAY", source="lsp", uncertain=False)      # text that the callee walks by position
            if L["layout"] == "GRID" and any((lab(f2, p2) or {}).get("layout") == "GRAPH" for f2, p2 in passed_to(fn, name)):
                L.update(layout="GRAPH", source="lsp", uncertain=False)
            if L["layout"] == "ARRAY" and POINTER_ROWS.search(t["type"]) and any(
                    (lab(f2, p2) or {}).get("layout") == "GRID" for f2, p2 in passed_to(fn, name)):
                L.update(layout="GRID", source="lsp")

    def struct_target(fn, name, seen=()):
        """The structure a node handle comes from: follow `x = y` assignments."""
        L = lab(fn, name)
        for d in sites.get((fn, name), []):
            m = d["assign_from"]
            y = m.group(2) if m else None
            if y is None and d["write"]:
                m2 = re.match(r"\s*&?\s*([A-Za-z_]\w*)\s*\[", d["rhs"])
                y = m2.group(1) if m2 else None
            Y = lab(fn, y) if y else None
            if Y and Y["layout"] == "ARRAY" and any((lab(fn, p) or {}).get("layout") == L["layout"] for p in params.get(fn, [])):
                continue                 # taken from a worklist: a node of the function's structure
            if Y and y != name and y not in seen and Y["layout"] in NODE_LAYOUTS + ("ARRAY", "GRAPH", "MAP_SET"):
                if Y.get("display") == "NODE_MARKER":
                    return Y.get("target") or struct_target(fn, y, seen + (name,))
                return y
        # created / walked in a function whose first structure parameter it belongs to
        for p in params.get(fn, []):
            P = lab(fn, p)
            if p != name and P and P["layout"] == L["layout"]:
                return p
        return None

    def range_target(fn, a, b):
        """lo/hi that reach the array only through mid: the target of an index
        marker computed from both."""
        for (f2, m), _ in tr.items():
            M = lab(f2, m)
            if f2 != fn or M.get("display") != "INDEX_MARKER":
                continue
            for d in sites.get((f2, m), []):
                if d["write"] and re.search(rf"\b{re.escape(a)}\b", d["rhs"]) and re.search(rf"\b{re.escape(b)}\b", d["rhs"]):
                    return M.get("target")
        return None

    def halved_by(fn, a, b) -> bool:
        """Some variable is the midpoint of a and b: a binary search, over an array or over the answers."""
        return any(d["write"] and re.search(r"/\s*2|>>\s*1", d["rhs"]) and {a, b} <= set(IDENT.findall(d["rhs"]))
                   for (f2, m), ds in sites.items() if f2 == fn for d in ds)

    searched = set()               # bounds of a binary search

    # display + target: structures and node handles
    first_struct_param = {}
    for fn, ps in params.items():
        for p in ps:
            P = lab(fn, p)
            if P and P["layout"] != "SCALAR":
                first_struct_param[fn] = p
                break
    # node handles: per function and node type, the handles that own a structure;
    # the others are markers when they are created, walked or copied from another
    # handle, or when the trace shows their nodes inside an owner's structure
    handles = collections.defaultdict(list)
    for (fn, name), t in tr.items():
        L = lab(fn, name)
        if L["layout"] in NODE_LAYOUTS and t["kind"] in ("POINTER", "STRUCT") and own(fn, name):
            handles[(fn, norm_type(t["type"]))].append(name)
    owners: Dict[Tuple[str, str], List[str]] = {}

    def side_by_side(fn, p, q) -> bool:
        """main passes two different variables of its own for parameters p and q."""
        a, b = params[fn].index(p), params[fn].index(q)
        for i, l in enumerate(lines):
            m = re.search(rf"\b{re.escape(fn)}\s*\((.*)\)", l) if fn_at(i) == "main" else None
            args = [x.strip(" &*") for x in m.group(1).split(",")] if m else []
            if len(args) > max(a, b) and args[a] != args[b] and all(("main", args[x]) in tr for x in (a, b)):
                return True
        return False

    for (fn, T), names in handles.items():
        p = first_struct_param.get(fn)
        container = next((n for (f2, n), t2 in tr.items() if f2 == fn and t2["kind"] == "ARRAY" and own(fn, n)
                          and elem_type(t2["type"]) == T), None)
        walks = lambda n: any(d["walk"] for d in sites.get((fn, n), []) if d["write"]) or any(
            re.search(rf"\blet\s+Some\(\s*(ref\s+|mut\s+)*{re.escape(n)}\s*\)", lines[d["line"]])
            for d in sites.get((fn, n), []))        # while let Some(nd) = cur
        inside = lambda n, o: node_of.get((fn, n), {}).get(o, 0.0)
        holds = lambda n: sum(inside(m, n) >= NODE_OF_MIN for m in names)
        created = lambda n: any(d["ctor"] for d in sites.get((fn, n), []) if d["write"])
        rank = sorted(names, key=lambda n: (walks(n) and not created(n), -holds(n), -len(sites.get((fn, n), [])), names.index(n)))
        own_T = [p if p in names else container or rank[0]]
        for n in rank:          # a second structure of the same type: in no owner's, and others are in it
            if n not in own_T and not walks(n) and holds(n) and all(inside(n, o) < NODE_OF_MIN for o in own_T):
                own_T.append(n)
        for n in names:         # separate structures: handed in side by side, or built / returned by the harness
            if n not in own_T and all(inside(n, o) < NODE_OF_MIN for o in own_T) and (
                    n in params.get(fn, []) and p in own_T and side_by_side(fn, p, n)
                    or fn == "main" and (n == "_result" or any(d["rhs"].startswith("crix_h_") for d in sites.get((fn, n), [])))):
                own_T.append(n)
        owners[(fn, T)] = own_T
    for (fn, name), t in tr.items():
        L = lab(fn, name)
        ss = sites.get((fn, name), [])
        if L["layout"] == "SCALAR":
            continue
        T = norm_type(t["type"])
        is_handle = name in handles.get((fn, T), [])
        is_param = name in params.get(fn, [])
        moves = any(d["walk"] or d["ctor"] or d["assign_from"] or re.match(r"\s*&?\s*\w+\s*[\[(]", d["rhs"])
                    for d in ss if d["write"])
        inside_owner = is_handle and not is_param and any(
            node_of.get((fn, name), {}).get(o, 0.0) >= NODE_OF_MIN for o in owners[(fn, T)])
        built_here = is_handle and len(handles[(fn, T)]) == 1 and first_struct_param.get(fn) is None \
            and any(d["ctor"] or re.search(r"\b[cm]alloc\b|\bnew\b", d["rhs"]) for d in ss if d["write"]) \
            and any(re.search(rf"\breturn\s+{re.escape(name)}\b", lines[d["line"]]) for d in ss)
        if is_handle and (constructor(fn) or built_here or (
                name not in owners[(fn, T)] and (moves or inside_owner))):
            # a walking / copied handle, or the node a constructor function builds and returns
            L.update(display="NODE_MARKER", source="lsp")
        else:
            L["display"] = "STRUCTURE"
    for (fn, name), t in tr.items():
        L = lab(fn, name)
        if L.get("display") == "NODE_MARKER":
            tgt = struct_target(fn, name)
            if tgt:
                L["target"] = tgt

    def bucket_array(fn, name) -> bool:
        """A hash table written as an array of chains: indexed, unlike a library map."""
        t = tr[(fn, name)]
        return t["kind"] == "ARRAY" and not any(rx.search(t["type"]) for rx, _ in TYPE_LAYOUT)

    def is_row(fn, name) -> bool:
        """One record taken from a container and read only by fixed positions: `for e in edges`, e[0], e[1]."""
        nm, taken, read = re.escape(name), False, False
        for l in {d["line"] for d in sites.get((fn, name), [])}:
            line = lines[l]
            if re.search(rf"\bfor\b[^=;]*?\b{nm}\b\s*(:|in\b)|\bfor\s+\w+\s*,\s*{nm}\s*:=\s*range\b", line) or re.search(
                    rf"\b{nm}\s*:?=\s*&?\w+(\.(front|top|back|pop|popleft|pop_front)\(|\[)", line):
                taken = True
                line = re.sub(rf"\b{nm}\b", "", line, count=1)
            if re.search(rf"\b{nm}\s*\[\s*\d+\s*\]\s*([-+*/]?=(?!=)|\+\+|--)", line):
                return False
            n = len(re.findall(rf"(?<!\.)\b{nm}\b", line))
            if n != len(re.findall(rf"(?<!\.)\b{nm}\s*\[\s*\d+\s*\](?!\s*\[)", line)):
                return False
            read = read or n > 0
        return taken and read

    def is_steps_table(fn, name) -> bool:
        """The constant moves of a grid walk: dirs = {-1, 0, 1, 0, -1}."""
        decl = [d for d in sites.get((fn, name), []) if d["write"] or re.search(rf"\b{re.escape(name)}\s*(\[\d*\]\s*)*[={{]", lines[d["line"]])]
        if len({d["line"] for d in decl}) != 1:
            return False
        rhs = re.split(rf"\b{re.escape(name)}\b", lines[decl[0]["line"]], maxsplit=1)[1]
        rhs = rhs[rhs.index("{"):] if "{" in rhs else rhs.partition("=")[2].split("#")[0]
        nums = re.findall(r"-?\b\d+\b", rhs)
        return len(nums) >= 4 and "-1" in nums and set(nums) <= {"-1", "0", "1"}

    for (fn, name), t in tr.items():
        L = lab(fn, name)
        if L.get("display") == "STRUCTURE" and own(fn, name) and name not in params.get(fn, []) and fn != "main" \
                and L["layout"] in ("ARRAY", "GRID") and (is_row(fn, name) or is_steps_table(fn, name)):
            L.update(display="HIDE", source="lsp")
        if name.startswith("~"):                  # Go's unnamed result: a copy of what is returned
            L.update(display="HIDE")
            L.pop("target", None)

    for (fn, name) in tr:                         # the same variable seen from a closure or a callee
        f = source_fn(fn, name)
        if f and lab(fn, name)["layout"] != "SCALAR" and lab(f, name).get("display") == "HIDE":
            lab(fn, name).update(display="HIDE")
            lab(fn, name).pop("target", None)

    # display + target: scalars
    indexed: Dict[Tuple[str, str], List[str]] = {}       # every array an index is used on
    only_result = set()             # WATCH just because it is returned: may still be the bound of a range
    for (fn, name), t in tr.items():
        L = lab(fn, name)
        if L["layout"] != "SCALAR":
            continue
        ss = sites.get((fn, name), [])
        if lang == "python" and name == "self":
            L["display"] = "HIDE"
            continue
        writes = sum(d["write"] for d in ss)
        # sizes and offsets are no positions: k in a[i - k], n in a[n - i - 1]
        offset = lambda d: d["minus"] or d["minuend"] and writes < 2
        subs = [d for d in ss if d["sub_of"] and d["sub_of"] != name and not d["char_key"]]
        settled = set(ivals(t["vals"][1:] if len(t["vals"]) > 2 else t["vals"]))
        if subs and writes < 2 and len(settled) <= 1 and any(
                re.search(rf"(\bfor\b|\bwhile\b).*(<=?\s*|\.\.=?\s*|\brange\((.*,\s*)?){re.escape(name)}\b(?!\s*[\[.(])", lines[d["line"]])
                and not re.search(rf"\bfor\b\s*\(?[^;=]*\b{re.escape(name)}\b\s*(,\s*\w+\s*)?(\bin\b|:|=)", lines[d["line"]]) for d in ss) \
                and not any(re.search(rf"\bfor\b[^;=]*?\b{re.escape(name)}\b\s*(,\s*\w+\s*)?(\bin\b|:=|:|=)", lines[d["line"]]) for d in ss):
            subs = []                     # never moves and ends a loop: a size, also in dp[n]
        if subs and writes < 2 and name in params.get(fn, []) and len(settled) <= 1 and all(d["plus"] and d["slice"] for d in subs):
            subs = []                     # the length of a piece
        if any(map(offset, subs)) and all(offset(d) or d["slice"] for d in subs):
            subs = []
        owners = collections.Counter(d["sub_of"] for d in subs)
        owners = collections.Counter({o: c for o, c in owners.items()
                                      if lab(fn, o) and (lab(fn, o).get("display") != "HIDE" and (lab(fn, o)["layout"] not in ("SCALAR", "MAP_SET")
                                                                                          or bucket_array(fn, o)))})
        for d in ss:          # counters and neighbours bound by a loop header
            l, nm = lines[d["line"]], re.escape(name)
            m = re.search(rf"\bfor\s+{nm}\s*(?:,\s*\w+)?\s*:=\s*range\s+(\w+)\s*\{{", l) \
                or re.search(rf"\bfor\s+{nm}\s*,.*\bin\s+enumerate\(\s*(\w+)\s*[,)]", l) \
                or re.search(rf"\bfor\s+\(\s*{nm}\s*,.*\bin\s+(\w+)\.iter(?:_mut)?\(\)\.enumerate\(", l)
            if m and (lab(fn, m.group(1)) or {}).get("layout", "SCALAR") not in ("SCALAR", "MAP_SET"):
                owners[m.group(1)] += 1
            # w of `for w in adj[u]` names a vertex: it indexes adj, whatever else it looks up
            m = re.search(rf"{EACH}(\w+)\s*\[", l)
            if m and m.group(1) == name and (lab(fn, m.group(2)) or {}).get("layout") == "GRAPH":
                owners[m.group(2)] += 100
        if owners and writes < 2:         # always the target's length: a size
            both = [(names[name].get("value"), str(names[o].get("len", 0))) for o in [owners.most_common(1)[0][0]]
                    for names in t["steps"] if name in names and o in names]
            if both and len(set(both)) == 1 and both[0][0] == both[0][1]:
                owners.clear()
        if owners:
            def outside(o) -> float:
                """Share of the steps where the value is not within [-1, len(o)]."""
                if any(re.search(rf"\b{re.escape(o)}\s*{NEST}\s*\[[^\]]*\b{re.escape(name)}\b", lines[d["line"]]) for d in subs):
                    return 0.0                    # a column: the trace gives the number of rows
                seen = bad = 0
                for names in t["steps"]:
                    v, x = names.get(name), names.get(o)
                    iv = ivals([v.get("value", "")]) if v else []
                    n = int(x.get("len", 0)) if x else 0
                    if iv and n:
                        seen += 1
                        bad += not -1 <= iv[0] <= n
                return bad / max(1, seen)

            ranked = [o for o, _ in owners.most_common()]
            tgt = next((o for o in ranked if outside(o) <= OUTSIDE_MAX), ranked[0])
            L.update(display="INDEX_MARKER", target=tgt, source="lsp")
            indexed[(fn, name)] = ranked
            if outside(tgt) > OUTSIDE_MAX:
                L["uncertain"] = True
            continue
        nm = re.escape(name)
        extreme = lambda d: d["write"] and d["rhs"] and not d["tuple"] and not re.search(rf"\b{nm}\b", d["rhs"]) and any(
            re.search(rf"\bif\b.*([<>]=?\s*{nm}\b(?!\s*[\[(.])|\b{nm}\s*[<>])", lines[l])
            for l in (d["line"], d["line"] - 1) if l >= 0)                       # if x > best: best = x
        value = lambda d: d["rhs"].split(";")[0]
        folded = lambda d: d["write"] and not d["tuple"] and re.search(rf"\b{nm}\b", value(d)) and re.search(
            rf"[+*^|]|^{nm}\.(max|min)\(", value(d)) and set(IDENT.findall(value(d))) - {name, "mod", "Mod"} - {
            x for x in IDENT.findall(value(d)) if x.isupper()}      # s = (s + x) % MOD
        flag = {str(v).lower() for v in t["vals"]} <= {"true", "false"}
        result = writes >= 2 and not flag and any(d["write"] and not re.match(r"\s*for\b", lines[d["line"]]) for d in ss) and any(d["returned"] for d in ss)
        # cnt++ away from any loop header: a count, not a loop counter
        counts = writes and any(re.search(rf"\b{nm}\s*(\+\+|\+=\s*1\b)|\+\+\s*{nm}\b", lines[d["line"]]) for d in ss) and not any(
            re.search(r"\b(for|while|loop)\b", lines[d["line"]]) for d in ss)
        text = any(d["method"] in ("push_back", "push", "push_str", "append") for d in ss) and any(d["returned"] for d in ss)
        if name == "_result":
            L.update(display="WATCH", source="lsp")       # the answer
        elif "json.Marshal(" in " ".join(lines[d["line"]] for d in ss if d["write"]) and name != "_result":
            L["display"] = "HIDE"
        elif any(d["sub_of"] and not lab(fn, d["sub_of"]) for d in ss):
            L["display"] = "HIDE"             # an index into something the trace does not show
        elif any(d["acc"] or extreme(d) or folded(d) for d in ss) or counts or text or result or (any(d["printed"] for d in ss) and writes):
            L.update(display="WATCH", source="lsp")
            if result and not counts and not any(d["acc"] or extreme(d) or folded(d) for d in ss):
                only_result.add((fn, name))
        else:
            L["display"] = "HIDE"

    # RANGE_BOUND: (a) two scalars compared with each other, one rising and one falling
    # (lo/hi, left/right); (b) two indices into the same ring buffer (head/tail, updated mod n)
    for (fn, name), t in tr.items():
        L = lab(fn, name)
        free = lambda n: lab(fn, n)["display"] in ("INDEX_MARKER", "HIDE", "RANGE_BOUND") or (fn, n) in only_result
        if L["display"] == "RANGE_BOUND" or not free(name):
            continue
        for d in sites.get((fn, name), []):
            for a, b in comparisons(lines[d["line"]]):
                other = b if a == name else a if b == name else None
                O = lab(fn, other) if other else None
                if not O or other == name or O["layout"] != "SCALAR" or not free(other):
                    continue
                ma, mb = monotone(ivals(t["vals"])), monotone(ivals(tr[(fn, other)]["vals"]))
                writes = lambda n: sum(x["write"] for x in sites.get((fn, n), []))
                # a search that ends at once moves neither bound: then mid = f(lo, hi) decides
                opposite = (ma or mb) and ma != mb or not (ma or mb) and halved_by(fn, name, other)
                if not (opposite and writes(name) >= 2 and writes(other) >= 2):
                    continue
                if L.get("target") and O.get("target") and L["target"] != O["target"]:
                    both = [x for x in indexed.get((fn, name), []) if x in indexed.get((fn, other), [])]
                    if not both or ma * mb >= 0:       # two pointers closing in on one array, not nested loops
                        continue
                    L["target"] = O["target"] = both[0]
                tgt = L.get("target") or O.get("target") or range_target(fn, name, other)
                if halved_by(fn, name, other):
                    searched.update({(fn, name), (fn, other)})
                for X in (L, O):
                    X.update(display="RANGE_BOUND", source="lsp")
                    if tgt:
                        X["target"] = tgt
    # a sliding window: two positions in one array that only move forward, and its length r - l
    for (fn, r), t in tr.items():
        R = lab(fn, r)
        if R["display"] != "INDEX_MARKER" or monotone(ivals(t["vals"])) != 1:
            continue
        for d in sites.get((fn, r), []):
            m = re.search(rf"\b{re.escape(r)}\s*(?:-|\+\s*1\s*-)\s*([A-Za-z_]\w*)\b(?!\s*[\[(.])", lines[d["line"]])
            X = lab(fn, m.group(1)) if m and (fn, m.group(1)) in tr else None
            if not X or X["layout"] != "SCALAR" or X["display"] not in ("INDEX_MARKER", "HIDE") or X.get("target", R["target"]) != R["target"]:
                continue
            l = m.group(1)
            from_l = any(re.search(rf"\b{re.escape(r)}\b\s*(:?=\s*{re.escape(l)}\b|in\s+range\(\s*{re.escape(l)}\b|in\s+{re.escape(l)}\s*\.\.)",
                                   lines[x["line"]]) for x in sites[(fn, r)])          # for j = i ..: nested loops
            if not from_l and monotone(ivals(tr[(fn, l)]["vals"])) == 1 and sum(x["write"] for x in sites.get((fn, l), [])) >= 2:
                for Y in (R, X):
                    Y.update(display="RANGE_BOUND", target=R["target"], source="lsp")
                break
    # the value a search over the answers tries: mid of lo / hi that bound no array
    for (fn, name), t in tr.items():
        if lab(fn, name)["display"] == "HIDE" and lab(fn, name)["layout"] == "SCALAR" and any(
                d["write"] and re.search(r"/\s*2|>>\s*1", d["rhs"]) and sum(
                    (fn, x) in searched and "target" not in lab(fn, x) for x in set(IDENT.findall(d["rhs"]))) >= 2
                for d in sites.get((fn, name), [])):
            lab(fn, name).update(display="WATCH", source="lsp")
    ring = collections.defaultdict(list)
    for (fn, name), t in tr.items():
        L = lab(fn, name)
        if L["display"] == "INDEX_MARKER" and any(re.search(rf"\b{re.escape(name)}\s*=.*%", lines[d["line"]])
                                                   for d in sites.get((fn, name), []) if d["write"]):
            ring[(fn, L["target"])].append(L)
    for (fn, tgt), Ls in ring.items():
        if len(Ls) == 2:
            for X in Ls:
                X.update(display="RANGE_BOUND")
            T = lab(fn, tgt)
            if T and T["layout"] == "ARRAY":
                T.update(layout="QUEUE", source="lsp")

    # (c) scalar parameters bounding a range of the function's structure parameter
    for fn, ps in params.items():
        P = first_struct_param.get(fn)
        sc = [p for p in ps if lab(fn, p) and lab(fn, p)["layout"] == "SCALAR"]
        if not P or len(sc) < 2:
            continue
        body = [lines[i] for i in range(fn_start[fn], len(lines)) if fn_at(i) == fn]
        js = [n for (f2, n) in tr if f2 == fn and lab(f2, n)["display"] in ("INDEX_MARKER", "HIDE")]
        for i, a in enumerate(sc):
            for b in sc[i + 1:]:
                cmp_ab = any((a, b) in comparisons(l) or (b, a) in comparisons(l) for l in body)
                via_j = any(re.search(rf"range\(\s*{a}\s*,\s*{b}\s*\)", l) for l in body) or any(
                    any(d["write"] and d["rhs"].split(";")[0].strip() == a for d in sites.get((fn, j), []))
                    and any((j, b) in comparisons(l) for l in body) for j in js)
                if cmp_ab or via_j:
                    for x in (a, b):
                        lab(fn, x).update(display="RANGE_BOUND", target=P, source="lsp")
                        lab(fn, x).pop("uncertain", None)

    # arrays used as a stack (an index both incremented and decremented) or a heap (2i+1, (i-1)/2)
    for (fn, name), t in tr.items():
        L = lab(fn, name)
        if L["display"] not in ("INDEX_MARKER", "RANGE_BOUND") or not L.get("target"):
            continue
        T = lab(fn, L["target"])
        if not T or T["layout"] != "ARRAY":
            continue
        ss = sites.get((fn, name), [])
        txt = [lines[d["line"]] for d in ss if d["write"]]
        inc = any(re.search(rf"{name}\s*(\+\+|\+=\s*1\b)|\+\+\s*{name}", l) for l in txt)
        dec = any(re.search(rf"{name}\s*(--|-=\s*1\b)|--\s*{name}", l) for l in txt)
        heap = any(re.search(r"2\s*\*\s*\w+\s*\+\s*[12]|\(\s*\w+\s*-\s*1\s*\)\s*/{1,2}\s*2", d["rhs"])
                   for d in ss if d["write"])
        if heap:
            T.update(layout="HEAP", source="lsp")
        elif inc and dec and L["display"] == "INDEX_MARKER" and not t["steps"][0].get(name, {}).get("value", "x").startswith("-"):
            loopish = any(re.search(rf"\bfor\b.*\b{name}\b", lines[d["line"]]) for d in ss)
            if not loopish:
                T.update(layout="STACK", source="lsp")

    # an index passed to a callee together with a structure: the callee's
    # markers point into that structure, so this one does too
    for (fn, name), t in tr.items():
        L = lab(fn, name)
        if L["layout"] != "SCALAR" or L["display"] not in ("HIDE", "WATCH"):
            continue
        for d in sites.get((fn, name), []):
            callee = d["arg_of"]
            if callee not in fn_start:
                continue
            marks = [lab(callee, q) for q in params.get(callee, []) if lab(callee, q)
                     and lab(callee, q)["display"] in ("INDEX_MARKER", "RANGE_BOUND")]
            m = re.search(rf"\b{re.escape(callee)}\s*\((.*)\)", lines[d["line"]])
            args = IDENT.findall(m.group(1)) if m else []
            structs = [x for x in args if lab(fn, x) and lab(fn, x)["layout"] != "SCALAR"]
            # n == len(a) is a size, not a position
            size = structs and any(names[structs[0]].get("len") for names in t["steps"] if structs[0] in names) and all(str(names[structs[0]].get("len", 0)) == names[name].get("value")
                                   for names in t["steps"] if name in names and structs[0] in names)
            if marks and structs and not size:
                L.update(display="INDEX_MARKER", target=structs[0], source="lsp")
                break

    # variables of caller frames that crix shows in a callee's steps: the label
    # of the function that declares them
    copy_shared_labels()

    # targets of node markers: the drawn structure that the trace shows their nodes
    # belong to; the code decides between equals, and alone when the trace is silent
    def drawn(fn, name):
        """`name`, or the structure it marks when it is itself a marker."""
        for _ in range(8):
            X = lab(fn, name) if name else None
            if not X or X["display"] == "STRUCTURE":
                return name if X else None
            name = X.get("target") if X["display"] == "NODE_MARKER" else None
        return None

    found = {}
    for (fn, name) in tr:
        L = lab(fn, name)
        if L["display"] != "NODE_MARKER" or not own(fn, name):
            continue
        code = drawn(fn, L.get("target"))
        share = {o: w for o, w in node_of.get((fn, name), {}).items()
                 if w >= NODE_OF_MIN and lab(fn, o) and lab(fn, o)["display"] == "STRUCTURE"}
        order = [n for (f2, n) in tr if f2 == fn]
        found[(fn, name)] = max(share, key=lambda o: (share[o], o == code, lab(fn, o)["layout"] == L["layout"],
                                                      own(fn, o), -order.index(o)
                                                      if o in order else -len(order))) if share else code
        if not found[(fn, name)]:       # no addresses (Go) and no assignment: the only candidate
            only = [o for (f2, o) in tr if f2 == fn and own(fn, o) and lab(fn, o)["display"] == "STRUCTURE"
                    and lab(fn, o)["layout"] == L["layout"]]
            found[(fn, name)] = only[0] if len(only) == 1 else None
    for (fn, name), tgt in found.items():
        lab(fn, name).pop("target", None)
        if tgt and tgt != name:
            lab(fn, name)["target"] = tgt
    copy_shared_labels()

    # primary per function
    primary: Dict[str, List[str]] = {}
    for fn in dict.fromkeys(k[0] for k in tr):
        structs = [n for (f, n) in tr if f == fn and lab(f, n)["display"] == "STRUCTURE"]
        if not structs:
            continue
        ps = [p for p in params.get(fn, []) if p in structs]
        if ps:
            primary[fn] = [ps[0]]
            continue
        votes = collections.Counter(lab(fn, n).get("target") for (f, n) in tr if f == fn)
        votes = collections.Counter({s: votes[s] for s in structs if votes[s]})
        if votes:
            primary[fn] = [votes.most_common(1)[0][0]]
            continue
        passed = [n for n in structs if any(d["arg_of"] in fn_names for d in sites.get((fn, n), []))]
        primary[fn] = [passed[0] if passed else min(structs, key=lambda n: min(
            [d["line"] for d in sites.get((fn, n), [])] or [10 ** 9]))]
    for key, L in labels.items():
        if not L.get("uncertain"):
            L.pop("uncertain", None)
        if L["display"] in MARKERS and "target" not in L and tuple(key.split("::", 1)) not in searched:
            L["uncertain"] = True
    return labels, primary


# ── Driver ────────────────────────────────────────────────────────────────────

def process(prog: str, lab: dict, cache: str) -> Optional[Tuple[str, Dict[str, dict], Dict[str, List[str]]]]:
    src = lab["source"] if os.path.isabs(lab["source"]) else os.path.join(REPO, lab["source"])
    tpath, ipath = os.path.join(cache, prog + ".jsonl"), os.path.join(cache, prog + ".scip.json")
    if not trace(src, tpath):
        return None
    idx = scip_index(src, ipath)
    if idx is None:       # labels without it would be worse, and look the same
        return None
    steps, functions = [], []
    with open(tpath) as f:
        for line in f:
            d = json.loads(line)
            if "vars" in d:       # skip header lines (symbol graph, program graph)
                steps.append(d)
            elif "plan_function" in d:
                functions.append(d["plan_function"])
    labels, primary = label_program(src, steps, idx, functions)
    return prog, labels, primary


def agreement(results, golds) -> None:
    """Per output: agreement with gold labels, overall and per label source."""
    stats = collections.defaultdict(lambda: [0, 0])
    per_class = collections.defaultdict(lambda: [0, 0])
    for prog, labels, primary in results:
        gold = golds[prog]
        g2 = gold.get("vars", {})
        for key, L in labels.items():
            fn, name = key.split("::", 1)
            g = lookup(g2, fn, name)
            if not g:
                continue
            src = L.get("source", "?") + ("/unc" if L.get("uncertain") else "")
            for out, ok in (("layout", L["layout"] == g["layout"]), ("display", L["display"] == g["display"])):
                for k in (out, f"{out} [{src}]"):
                    stats[k][0] += ok
                    stats[k][1] += 1
            per_class[("display", g["display"])][0] += L["display"] == g["display"]
            per_class[("display", g["display"])][1] += 1
            per_class[("layout", g["layout"])][0] += L["layout"] == g["layout"]
            per_class[("layout", g["layout"])][1] += 1
            if g["display"] in MARKERS and g.get("target") and L["display"] in MARKERS:
                stats["target (both markers)"][0] += L.get("target") == g["target"]
                stats["target (both markers)"][1] += 1
        for fn, names in gold.get("primary", {}).items():
            if fn in {k.split("::")[0] for k in labels}:
                stats["primary"][0] += bool(primary.get(fn)) and primary[fn][0] in names
                stats["primary"][1] += 1
    for k in sorted(stats):
        a, n = stats[k]
        print(f"  {k:32s} {a / max(1, n):.3f}  (n={n})")
    print("  per gold class (recall):")
    for (o, c), (a, n) in sorted(per_class.items()):
        print(f"    {o:8s} {c:12s} {a / max(1, n):.3f} (n={n})")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--labels", default=os.path.join(HERE, "real_labels"))
    ap.add_argument("--cache", default="", help="default: autolabel_cache/<label dir name>")
    ap.add_argument("--limit", type=int, default=0)
    ap.add_argument("--jobs", type=int, default=6)
    ap.add_argument("--out", default="", help="write proposals as label files to this dir")
    args = ap.parse_args()
    cache = args.cache or os.path.join(CACHE, os.path.basename(os.path.normpath(args.labels)))
    os.makedirs(cache, exist_ok=True)
    os.environ["PATH"] = tool_env()["PATH"]

    golds = {}
    for name in sorted(os.listdir(args.labels)):
        if name.endswith(".json"):
            with open(os.path.join(args.labels, name)) as f:
                golds[name[:-5]] = json.load(f)
    progs = list(golds)
    if args.limit:
        progs = progs[::max(1, len(progs) // args.limit)][:args.limit]
    with ProcessPoolExecutor(max_workers=args.jobs) as ex:
        results = [r for r in ex.map(process, progs, [golds[p] for p in progs], [cache] * len(progs), chunksize=8) if r]
    print(f"labelled {len(results)}/{len(progs)} programs ({args.labels})")
    agreement(results, golds)
    if args.out:
        os.makedirs(args.out, exist_ok=True)
        for prog, labels, primary in results:
            with open(os.path.join(args.out, prog + ".json"), "w") as f:
                extra = {k: v for k, v in golds[prog].items() if k not in ("source", "vars", "primary")}
                json.dump({"source": golds[prog]["source"], "vars": labels, "primary": primary, **extra}, f, indent=1)


if __name__ == "__main__":
    main()
