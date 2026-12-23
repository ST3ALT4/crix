#!/usr/bin/env python3
"""Train the model with several seeds and pick the best one, on validation scores only.

  python3 compare.py                 # 3 seeds (skips finished runs)
  python3 compare.py --report        # only print the table of the finished runs

The test sets are scored afterwards, once, by evaluate.py.
"""
import argparse
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
RUNS = os.path.join(HERE, "runs")
DATA = os.path.join(HERE, "..", "data", "leetcode", "data", "arena", "train")


def run_dir(seed: int) -> str:
    return os.path.join(RUNS, f"gcn_s{seed}")


def finished(out: str) -> bool:
    return os.path.exists(os.path.join(out, "done"))


def run(seed: int) -> None:
    out = run_dir(seed)
    if finished(out):
        print(f"{os.path.relpath(out, HERE)}: finished already", flush=True)
        return
    print(f"== seed {seed}", flush=True)
    subprocess.run([sys.executable, os.path.join(HERE, "train.py"), "--data", DATA, "--out", out, "--seed", str(seed)],
                   check=True, cwd=HERE)
    open(os.path.join(out, "done"), "w").close()


def best(out: str) -> dict:
    with open(os.path.join(out, "log.jsonl")) as f:
        return max((json.loads(l) for l in f), key=lambda r: r["score"])


def report(seeds: list) -> None:
    done = {s: best(run_dir(s)) for s in seeds if finished(run_dir(s))}
    if not done:
        print("no finished runs")
        return
    print(f"\n{'seed':>4s} {'score':>7s}   layout display  target primary")
    for s, r in done.items():
        parts = [r["leetcode"][k] for k in ("layout_basic", "display", "target", "primary")]
        print(f"{s:4d} {r['score']:7.4f}   " + "  ".join(f"{p:.4f}" for p in parts))
    if len(done) < len(seeds):
        print("not all runs are finished: no choice yet")
        return
    print(f"\nchosen: {os.path.relpath(run_dir(max(done, key=lambda s: done[s]['score'])), HERE)}/best.pt")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--seeds", type=int, nargs="+", default=[0, 1, 2])
    ap.add_argument("--report", action="store_true")
    args = ap.parse_args()
    if not args.report:
        for seed in args.seeds:
            run(seed)
    report(args.seeds)


if __name__ == "__main__":
    main()
