#!/usr/bin/env python3
"""Train every candidate model and pick one, on validation scores only.

  python3 compare.py                 # pretrain, then 3 seeds of each candidate (skips finished runs)
  python3 compare.py --report        # only print the table of the finished runs

Candidates:
  gcn        staged relational GCN (gcn.py)
  bert       Trace-BERT from scratch (model.py)
  bert_pre   Trace-BERT pretrained without labels (pretrain.py)

Rule: the simplest candidate (in the order above) whose mean validation score is
within the spread between seeds of the best one. So bert must clearly beat gcn,
and bert_pre must clearly beat both. The test sets are scored afterwards, once,
by evaluate.py.
"""
import argparse
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
RUNS = os.path.join(HERE, "runs")
DATA = os.path.join(HERE, "..", "data", "leetcode", "data", "arena", "train")
PRETRAINED = os.path.join(RUNS, "pretrain", "pretrained.pt")
CANDIDATES = {"gcn": ["--size", "gcn"], "bert": ["--size", "full"], "bert_pre": ["--init", PRETRAINED]}   # simplest first


def finished(out: str) -> bool:
    return os.path.exists(os.path.join(out, "done"))


def run(script: str, out: str, args: list) -> None:
    if finished(out):
        print(f"{os.path.relpath(out, HERE)}: finished already", flush=True)
        return
    print(f"== {script} {' '.join(args)}", flush=True)
    subprocess.run([sys.executable, os.path.join(HERE, script), "--data", DATA, "--out", out, *args], check=True, cwd=HERE)
    open(os.path.join(out, "done"), "w").close()


def best(out: str) -> dict:
    with open(os.path.join(out, "log.jsonl")) as f:
        return max((json.loads(l) for l in f), key=lambda r: r["score"])


def report(seeds: list) -> None:
    rows = {}
    for name in CANDIDATES:
        outs = [os.path.join(RUNS, f"{name}_s{s}") for s in seeds]
        got = [best(o) for o in outs if finished(o)]
        if got:
            scores = [r["score"] for r in got]
            rows[name] = (sum(scores) / len(scores), max(scores) - min(scores), got)
    if not rows:
        print("no finished runs")
        return
    print(f"\n{'model':9s} {'runs':>4s} {'mean':>7s} {'spread':>7s}   layout display  target primary (means)")
    for name, (mean, spread, got) in rows.items():
        parts = [sum(r["leetcode"][k] for r in got) / len(got) for k in ("layout_basic", "display", "target", "primary")]
        print(f"{name:9s} {len(got):4d} {mean:7.4f} {spread:7.4f}   " + "  ".join(f"{p:.4f}" for p in parts))
    if len(rows) < len(CANDIDATES) or any(len(r[2]) < len(seeds) for r in rows.values()):
        print("not all runs are finished: no choice yet")
        return
    top = max(rows, key=lambda n: rows[n][0])
    for name in CANDIDATES:      # the simplest model that is not clearly worse than the best
        margin = max(rows[name][1], rows[top][1])
        if rows[top][0] - rows[name][0] <= margin:
            break
    seed = max(seeds, key=lambda s: best(os.path.join(RUNS, f"{name}_s{s}"))["score"])
    print(f"\nchosen: {name} (best mean: {top}) -> {os.path.join('runs', f'{name}_s{seed}', 'best.pt')}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--seeds", type=int, nargs="+", default=[0, 1, 2])
    ap.add_argument("--only", nargs="+", choices=list(CANDIDATES), default=list(CANDIDATES), help="train only these")
    ap.add_argument("--report", action="store_true")
    args = ap.parse_args()
    if not args.report:
        if "bert_pre" in args.only:
            run("pretrain.py", os.path.dirname(PRETRAINED), [])
        for seed in args.seeds:      # seed by seed, so an interrupted comparison is still a fair one
            for name in args.only:
                opts = CANDIDATES[name]
                run("train.py", os.path.join(RUNS, f"{name}_s{seed}"), [*opts, "--seed", str(seed)])
    report(args.seeds)


if __name__ == "__main__":
    main()
