#!/usr/bin/env python3
"""C++ (ONNX Runtime) vs PyTorch on the same program: same inputs, same plans.

  python3 test_parity.py CHECKPOINT.pt MODEL_DIR [sources...]

Runs `crix-features --plan-inputs --model=MODEL_DIR` (C++ computes the inputs,
runs the exported model and decodes), feeds the dumped inputs to the PyTorch
checkpoint and compares logits and every decoded decision.
"""
import json
import os
import subprocess
import sys
import tempfile

import torch

from evaluate import decode
from features import DISPLAYS, LAYOUTS, collate, program_example
from model import load
from real_eval import tool_env

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
SOURCES = ["model/data/real_programs/binary_search.c", "model/data/real_programs/linked_list.cpp", "model/data/real_programs/graph_bfs.py", "model/data/real_programs/bst.go",
           "model/data/real_programs/hash_buckets.rs"]


def check(model, model_dir: str, src: str) -> bool:
    r = subprocess.run([os.path.join(REPO, "build", "crix-features"), "--plan-inputs", f"--model={model_dir}",
                        "--max-steps=100", src], cwd=REPO, env=tool_env(), capture_output=True, text=True, timeout=600)
    if r.returncode:
        print(f"  {src}: crix-features failed: {r.stderr.strip()[-200:]}")
        return False
    cpp = [json.loads(l)["plan"] for l in r.stdout.splitlines() if l.startswith('{"plan":')]
    with tempfile.NamedTemporaryFile("w", suffix=".jsonl") as f:
        f.write(r.stdout)
        f.flush()
        ex = program_example(f.name)
    if ex is None or ex["program"]["T"] == 0:
        print(f"  {src}: no program graph")
        return False
    # one function at a time, as C++ runs it
    logits = []
    with torch.no_grad():
        for fn in ex["functions"]:
            logits.append([x[0] for x in model(collate([dict(ex, functions=[fn])], "cpu"))])
    V = max(f["V"] for f in ex["functions"])
    F = len(logits)
    lay, dis = torch.zeros(F, V, len(LAYOUTS)), torch.zeros(F, V, len(DISPLAYS))
    tgt, pri = torch.full((F, V, V + 1), -1e4), torch.zeros(F, V)
    worst = 0.0
    for k, (l, c) in enumerate(zip(logits, cpp)):
        v = l[0].shape[0]
        lay[k, :v], dis[k, :v], pri[k, :v] = l[0], l[1], l[3]
        tgt[k, :v, :v], tgt[k, :v, -1] = l[2][:, :v], l[2][:, v]
        for key, x in (("layout", l[0]), ("display", l[1]), ("target", l[2]), ("primary_score", l[3])):
            worst = max(worst, float((torch.tensor(c[key]) - x.flatten()).abs().max()))
    bad = int(len(cpp) != F)
    for f, p, c in zip(ex["functions"], decode(ex["functions"], lay, dis, tgt, pri), cpp):
        name = lambda i: None if i is None else f["names"][i]  # noqa: E731
        bad += name(p["primary"]) != c["primary"]
        for (l, d, t), v in zip(p["vars"], c["vars"]):
            bad += (LAYOUTS[l], DISPLAYS[d], name(t)) != (v["layout"], v["display"], v["target"])
    print(f"  {src}: {F} functions, {sum(f['V'] for f in ex['functions'])} variables, {bad} mismatches, "
          f"max |logit difference| {worst:.1e}")
    return bad == 0 and worst < 1e-2


def main():
    model, model_dir = load(sys.argv[1]), os.path.abspath(sys.argv[2])
    ok = [check(model, model_dir, s) for s in sys.argv[3:] or SOURCES]
    print("parity OK" if all(ok) else f"parity FAILED on {ok.count(False)} program(s)")
    sys.exit(not all(ok))


if __name__ == "__main__":
    main()
