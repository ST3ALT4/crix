#!/usr/bin/env python3
"""
sonnet_label.py

Labels programs with Claude Sonnet, from the code and a summary of the trace.
It is never shown the labeller's or the hand labels, only the variable names.

  python3 model/data/sonnet_label.py --keys DIR --traces DIR --out DIR [--every N] [--budget USD]

--keys    label files whose "vars" keys and "source" say what to label
--traces  the jsonl traces of the same programs
Calls go through `claude -p` (the logged-in plan). Finished programs are
skipped, so an interrupted run can be repeated.
"""

import argparse
import json
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
from autolabel import base_name, short_function  # noqa: E402
from labels import validate  # noqa: E402

MODEL = "claude-sonnet-5-6"
TASK = """You label variables of small programs for a code visualizer. Follow this guide.

%s

# Task
For each program you get its numbered source and, per variable (function::name), its debugger type,
largest length and sampled values from a real run. Label every listed variable, judging by what the
code does with it in that function.
Reply with plain lines only, no prose and no code fences:
@ <program id>
<function::name>|<layout>|<display>|<target or ->
...
primary|<function>|<variable>
A variable listed under a function that does not declare it belongs to a caller (or an enclosing
function): give it the same label as in the function that declares it.
A SCALAR is never a STRUCTURE or a NODE_MARKER: an integer that names a graph vertex is an INDEX_MARKER.
An input the function only reads (a search key, a value to insert or store) is HIDE, not WATCH.
Copy each listed key exactly. The target is a bare variable name of the same function, given only for
NODE_MARKER, INDEX_MARKER and RANGE_BOUND. Give one primary line for each function that has a
STRUCTURE variable."""


def guide() -> str:
    """The class definitions of LABELING.md, without the parts about files and scoring."""
    with open(os.path.join(HERE, "LABELING.md")) as f:
        text = f.read()
    return text[text.index("## Layout"):text.index("## Where labels come from")]


def describe(prog: str, lab: dict, traces: str) -> str:
    src = lab["source"] if os.path.isabs(lab["source"]) else os.path.join(REPO, lab["source"])
    with open(src, encoding="utf-8", errors="replace") as f:
        code = "\n".join(f"{i} {l}" for i, l in enumerate(f.read().splitlines(), 1))
    seen: dict = {}
    with open(os.path.join(traces, prog + ".jsonl")) as f:
        for line in f:
            d = json.loads(line)
            for v in d.get("vars", []) if "step" in d else []:
                s = seen.setdefault(f"{short_function(d['function'])}::{base_name(v['name'])}", ["", 0, []])
                s[0] = s[0] or v.get("type", "")
                s[1] = max(s[1], int(v.get("len", 0) or 0))
                x = str(v.get("value", ""))[:24]
                if not s[2] or s[2][-1] != x:
                    s[2].append(x)
    rows = []
    for k in lab["vars"]:
        typ, n, vals = seen.get(k, ["?", 0, []])
        vals = vals if len(vals) <= 6 else vals[:4] + [".."] + vals[-2:]
        rows.append(f"{k} | {typ[:70]} | len {n} | {' , '.join(vals)}")
    return f"@ {prog}\n{code}\nVariables:\n" + "\n".join(rows)


def ask(progs: list, labs: dict, args) -> dict:
    prompt = "\n\n".join(describe(p, labs[p], args.traces) for p in progs)
    cmd = ["claude", "-p", "--model", MODEL, "--effort", args.effort, "--tools", "", "--strict-mcp-config",
           "--setting-sources", "", "--disable-slash-commands", "--no-session-persistence",
           "--output-format", "json", "--max-budget-usd", str(args.call_budget), "--system-prompt", TASK % guide()]
    with tempfile.TemporaryDirectory() as cwd:
        r = subprocess.run(cmd, input=prompt, capture_output=True, text=True, cwd=cwd, timeout=1200)
    try:
        d = json.loads(r.stdout)
    except ValueError:
        return {"error": (r.stderr or r.stdout)[-300:], "cost": 0.0}
    out = {"cost": d.get("total_cost_usd", 0.0), "usage": d.get("usage", {}), "models": list(d.get("modelUsage", {}))}
    if d.get("is_error"):
        return {**out, "error": str(d.get("result"))[-300:]}
    got: dict = {p: {"vars": {}, "primary": {}} for p in progs}
    cur = None
    for line in d["result"].splitlines():
        line = line.strip()
        if line.startswith("@"):
            cur = got.get(line[1:].strip())
            continue
        f = [x.strip() for x in line.split("|")]
        if cur is None:
            continue
        if f[0] == "primary" and len(f) == 3:
            cur["primary"][f[1]] = [f[2]]
        elif len(f) == 4:
            L = {"layout": f[1], "display": f[2], "source": "sonnet"}
            if f[3] not in ("-", ""):
                L["target"] = f[3].split("::")[-1]
            cur["vars"][f[0]] = L
    out["bad"] = []
    for p in progs:
        lab = {"source": labs[p]["source"], **got[p]}
        missing, extra = set(labs[p]["vars"]) - set(lab["vars"]), set(lab["vars"]) - set(labs[p]["vars"])
        errs = validate(lab)
        if missing or extra or errs:
            out["bad"].append((p, sorted(missing)[:3], sorted(extra)[:3], errs[:3]))
        else:
            with open(os.path.join(args.out, p + ".json"), "w") as fh:
                json.dump(lab, fh, indent=1)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--keys", required=True)
    ap.add_argument("--traces", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--every", type=int, default=1, help="take every Nth program")
    ap.add_argument("--per-call", type=int, default=7)
    ap.add_argument("--jobs", type=int, default=3)
    ap.add_argument("--effort", default="medium")
    ap.add_argument("--budget", type=float, default=1.0, help="start no new calls past this (API prices)")
    ap.add_argument("--call-budget", type=float, default=0.5)
    ap.add_argument("--dry", action="store_true", help="print the size of the prompts, send nothing")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    names = sorted(n[:-5] for n in os.listdir(args.keys) if n.endswith(".json"))[::args.every]
    labs = {}
    for n in names:
        if not os.path.exists(os.path.join(args.out, n + ".json")):
            with open(os.path.join(args.keys, n + ".json")) as f:
                labs[n] = json.load(f)
    todo = list(labs)
    calls = [todo[i:i + args.per_call] for i in range(0, len(todo), args.per_call)]
    if args.dry:
        text = [describe(p, labs[p], args.traces) for p in todo]
        print(f"{len(todo)} programs, {len(calls)} calls, {sum(map(len, text))} characters")
        print(text[0][-900:])
        return
    spent = 0.0
    with ThreadPoolExecutor(args.jobs) as ex:
        for i in range(0, len(calls), args.jobs):
            if spent >= args.budget:
                print("budget reached")
                break
            for r in ex.map(lambda c: ask(c, labs, args), calls[i:i + args.jobs]):
                spent += r["cost"]
                u = r.get("usage", {})
                print(f"${r['cost']:.3f} out={u.get('output_tokens')} {r.get('models')} "
                      f"{r.get('error', '')} {r.get('bad') or ''}", flush=True)
    print(f"done {sum(os.path.exists(os.path.join(args.out, n + '.json')) for n in names)}/{len(names)}, ${spent:.2f}")


if __name__ == "__main__":
    main()
