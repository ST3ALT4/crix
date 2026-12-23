#!/usr/bin/env python3
"""Export a trained plan model to ONNX, for src/model/plan_model.cpp.

  python3 export_onnx.py runs/plan/best.pt ../../models/plan
writes function.onnx and plan.json (label names, sizes, version), and checks
ONNX Runtime against PyTorch on random inputs of other sizes.

function.onnx  var_own, var_flags [1, V]; var_type [1, V, TYPE_LEN]; snap_cat [1, S, V, NUM_CAT];
               snap_seen [1, S, V]; rel [1, NUM_RELATIONS, V, V] float
               -> layout [1, V, L], display [1, V, D], target [1, V, V + 1], primary [1, V]
All integer inputs are int64.
"""
import json
import os
import sys

import numpy as np
import onnxruntime as ort
import torch
import torch.nn as nn

from features import CAT_SIZES, DISPLAYS, LAYOUTS, LEX_VOCAB, NUM_FLAGS, NUM_RELATIONS, TYPE_LEN, VERSION
from model import load

FUNCTION_IN = ["var_own", "var_flags", "var_type", "snap_cat", "snap_seen", "rel"]
FUNCTION_OUT = ["layout", "display", "target", "primary"]


class FunctionGraph(nn.Module):
    def __init__(self, m):
        super().__init__()
        self.m = m

    def forward(self, var_own, var_flags, var_type, snap_cat, snap_seen, rel):
        mask = torch.ones_like(var_own, dtype=torch.float32)
        return self.m({"var_own": var_own, "var_flags": var_flags, "var_type": var_type, "snap_cat": snap_cat,
                       "snap_seen": snap_seen, "var_mask": mask, "rel": rel})


def random_inputs(V, S, seed):
    g = torch.Generator().manual_seed(seed)
    ri = lambda hi, *s: torch.randint(0, hi, s, generator=g)  # noqa: E731
    return (ri(2, 1, V), ri(1 << NUM_FLAGS, 1, V), ri(LEX_VOCAB, 1, V, TYPE_LEN),
            torch.stack([ri(n, 1, S, V) for n in CAT_SIZES], -1), ri(2, 1, S, V),
            torch.rand(1, NUM_RELATIONS, V, V, generator=g) * (torch.rand(1, NUM_RELATIONS, V, V, generator=g) < 0.1))


def export(model, out):
    g = FunctionGraph(model).eval()
    fn = random_inputs(9, 5, 0)
    path = os.path.join(out, "function.onnx")
    with torch.no_grad():
        torch.onnx.export(g, fn, path, input_names=FUNCTION_IN, output_names=FUNCTION_OUT, opset_version=17, dynamo=False,
                          dynamic_axes={**{k: {1: "V"} for k in FUNCTION_IN[:3] + FUNCTION_OUT},
                                        "target": {1: "V", 2: "V1"}, "snap_cat": {1: "S", 2: "V"},
                                        "snap_seen": {1: "S", 2: "V"}, "rel": {2: "V", 3: "V"}})
    run = ort.InferenceSession(path, providers=["CPUExecutionProvider"])
    err = 0.0
    for seed, (V, S) in enumerate([(14, 16), (1, 1), (64, 16)], 1):
        fn = random_inputs(V, S, seed)
        with torch.no_grad():
            ref = g(*fn)
        outs = run.run(None, {k: v.numpy() for k, v in zip(FUNCTION_IN, fn)})
        err = max(err, *(float(np.abs(a - b.numpy()).max()) for a, b in zip(outs, ref)))
    return err


def main():
    model, out = load(sys.argv[1]), sys.argv[2]
    os.makedirs(out, exist_ok=True)
    err = export(model, out)
    with open(os.path.join(out, "plan.json"), "w") as f:
        json.dump({"version": VERSION, "kind": "gcn", "d": model.c.d, "layouts": LAYOUTS, "displays": DISPLAYS},
                  f, indent=1)
        f.write("\n")
    print(f"exported to {out}; max |onnx - torch| = {err:.2e}")
    assert err < 1e-2, err


if __name__ == "__main__":
    main()
