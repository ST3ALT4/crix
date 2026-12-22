#!/usr/bin/env python3
"""LeetCode answers -> harness runs: the training programs, traced exactly as a crix user's Arena run.

For each (problem, language, solution) of data/{train,test}.jsonl (fetch_leetcode.py):
  1. the problem's first example input line ("nums = [2,7,11,15], target = 9") + the answer -> a testcase
  2. `crix-features --arena=SPEC --harness-out=SRC --plan-inputs --values` wraps it in the harness
     harness (src/runtime/harness_generator.cpp), traces it and dumps every model input
  3. a label stub for autolabel.py, whose trace cache is the features dir (nothing is traced twice)

Deterministic: no LLM. Re-running resumes; status.jsonl records every attempt.

  python3 build_arena.py --split train --per 1 --jobs 6
  python3 ../autolabel.py --labels data/arena/train/stubs --cache data/arena/train/features \\
      --out data/arena/train/labels --jobs 4
"""
import argparse
import collections
import json
import os
import random
import re
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, "data")
REPO = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
sys.path.insert(0, os.path.join(REPO, "model"))
from real_eval import tool_env  # noqa: E402

EXT = {"c": ".c", "cpp": ".cpp", "rust": ".rs", "go": ".go", "python": ".py"}
INPUT_LINE = re.compile(r"^\s*(?:\*\*|<strong>)?Input:?(?:\*\*|</strong>)?:?[ \t]*(.*?)\s*$", re.M)
STOP = re.compile(r"^\s*(?:\*\*|<strong>)?(?:Output|Explanation)\b|^\s*```", re.M)


def balanced(s: str) -> bool:
    depth, quote = 0, False
    for i, c in enumerate(s):
        if c == '"' and (i == 0 or s[i - 1] != "\\"):
            quote = not quote
        elif not quote and c in "[{(":
            depth += 1
        elif not quote and c in "]})":
            depth -= 1
    return depth == 0 and not quote


def example_input(description: str) -> str:
    """The first example's input line, or "" (design problems: a list of operations, no "name = value")."""
    for m in INPUT_LINE.finditer(description):
        s = m.group(1)
        if not s.strip() or not balanced(s) or s.rstrip().endswith(("=", ",")):   # the value continues on the next lines (a grid per row)
            rest = description[m.end():]
            stop = STOP.search(rest)
            s = (s + " " + rest[:stop.start() if stop else 2000]).strip()
            s = re.sub(r"\s*\n\s*", "", s)
        s = re.sub(r"\\([\[\]_*()#<>-])", r"\1", s.strip().strip("`").strip())   # markdown escapes
        if "=" in s and not s.startswith("["):
            return s
    return ""


def run_one(job: dict, args) -> dict:
    name, out = job["name"], args.out
    spec_p = os.path.join(out, "specs", name + ".json")
    src_p = os.path.join(out, "src", name)
    feat_p = os.path.join(out, "features", name + ".jsonl")
    stub_p = os.path.join(out, "stubs", name + ".json")
    if os.path.exists(feat_p) and os.path.getsize(feat_p) > 0:
        return {"name": name, "stage": "cached"}
    with open(spec_p, "w") as f:
        json.dump({"language": job["lang"], "code": job["solution"], "example": job["example"]}, f, indent=1)
    t0 = time.time()
    cmd = [args.exe, f"--arena={spec_p}", f"--harness-out={src_p}",
           "--plan-inputs", "--values", f"--max-steps={args.max_steps}"]
    try:
        with open(feat_p + ".part", "w") as f:
            r = subprocess.run(cmd, cwd=REPO, env=tool_env(), stdout=f, stderr=subprocess.PIPE, text=True,
                               timeout=args.timeout)
        err = r.stderr.strip()
        ok = r.returncode == 0
    except subprocess.TimeoutExpired:
        ok, err = False, "timeout"
    rec = {"name": name, "id": job["id"], "lang": job["lang"], "secs": round(time.time() - t0, 1)}
    if not ok:
        os.remove(feat_p + ".part")
        rec["stage"] = "harness" if "harness:" in err else "compile" if "ompil" in err else "trace"
        rec["error"] = err[-300:]
        return rec
    n_steps = 0
    with open(feat_p + ".part") as f:
        n_steps = sum(1 for line in f if line.startswith('{"program": '))
    if n_steps == 0:
        os.remove(feat_p + ".part")
        rec.update(stage="empty")
        return rec
    os.replace(feat_p + ".part", feat_p)
    with open(stub_p, "w") as f:
        json.dump({"source": src_p, "vars": {}, "primary": {}, "problem": job["id"], "title": job["title"],
                   "tags": job["tags"]}, f)
    rec.update(stage="ok", steps=n_steps)
    return rec


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--split", default="train", choices=["train", "test"])
    ap.add_argument("--per", type=int, default=1, help="solutions per (problem, language)")
    ap.add_argument("--langs", default=",".join(EXT))
    ap.add_argument("--limit", type=int, default=0, help="at most this many programs (0 = all)")
    ap.add_argument("--jobs", type=int, default=6)
    ap.add_argument("--max-steps", type=int, default=300)
    ap.add_argument("--timeout", type=int, default=180)
    ap.add_argument("--exe", default=os.path.join(REPO, "build", "crix-features"))
    ap.add_argument("--out", default="")
    args = ap.parse_args()
    args.out = os.path.abspath(args.out or os.path.join(DATA, "arena", args.split))
    for d in ("specs", "src", "features", "stubs"):
        os.makedirs(os.path.join(args.out, d), exist_ok=True)

    langs = set(args.langs.split(","))
    seen = collections.Counter()
    jobs, no_example = [], set()
    with open(os.path.join(DATA, args.split + ".jsonl")) as f:
        for line in f:
            r = json.loads(line)
            if r["lang"] not in langs:
                continue
            ex = example_input(r["description"])
            if not ex:
                no_example.add(r["id"])
                continue
            k = seen[(r["id"], r["lang"])]
            if k >= args.per:
                continue
            seen[(r["id"], r["lang"])] += 1
            jobs.append({"name": f"{r['id']:04d}_{r['lang']}_{k}{EXT[r['lang']]}", "id": r["id"], "lang": r["lang"],
                         "title": r["title"], "tags": r["tags"], "solution": r["solution"], "example": ex})
    if args.limit:
        jobs = jobs[::max(1, len(jobs) // args.limit)][:args.limit]   # spread over problems and languages
    else:
        random.Random(0).shuffle(jobs)   # any prefix of a long run is a sample of the whole set
    print(f"{len(jobs)} programs ({len(no_example)} problems without an example input)", flush=True)

    stats = collections.Counter()
    per_lang = collections.defaultdict(collections.Counter)
    with open(os.path.join(args.out, "status.jsonl"), "a") as status, ThreadPoolExecutor(args.jobs) as ex:
        for i, rec in enumerate(ex.map(lambda j: run_one(j, args), jobs), 1):
            stats[rec["stage"]] += 1
            per_lang[rec.get("lang", "?")][rec["stage"]] += 1
            if rec["stage"] != "cached":
                status.write(json.dumps(rec) + "\n")
                status.flush()
            if i % 50 == 0 or i == len(jobs):
                print(f"  {i}/{len(jobs)} {dict(stats)}", flush=True)
    for lang, c in sorted(per_lang.items()):
        print(f"  {lang:7s} {dict(c)}")


if __name__ == "__main__":
    main()
