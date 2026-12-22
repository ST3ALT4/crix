#!/usr/bin/env python3
"""Export a trained plan model to ONNX, for src/model/plan_model.cpp.

  python3 export_onnx.py runs/plan/best.pt ../../models/plan
writes program.onnx, function.onnx and plan.json (label names, sizes, version,
model kind), and checks ONNX Runtime against PyTorch on random inputs of
another size. A gcn model (gcn.py) reads no code: it has no program.onnx, and
its function.onnx takes no node_emb / var_node.

program.onnx   tok_lex, tok_sym, tok_role [1, T]; node_kind, node_param [1, N];
               node_hover [1, N, HOVER_LEN]                           -> node_emb [1, N, d]
function.onnx  node_emb [1, N, d] float; var_node, var_own, var_flags [1, V]; var_type [1, V, TYPE_LEN];
               snap_cat [1, S, V, NUM_CAT]; snap_seen [1, S, V]; rel [1, NUM_RELATIONS, V, V] float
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

from features import (CAT_SIZES, DISPLAYS, HOVER_LEN, LAYOUTS, LEX_VOCAB, MAX_NODES, NUM_FLAGS, NUM_RELATIONS,
                      TOKEN_ROLES, TYPE_LEN, VERSION)
from model import load

PROGRAM_IN = ["tok_lex", "tok_sym", "tok_role", "node_kind", "node_param", "node_hover"]
FUNCTION_IN = ["node_emb", "var_node", "var_own", "var_flags", "var_type", "snap_cat", "snap_seen", "rel"]
FUNCTION_OUT = ["layout", "display", "target", "primary"]
GCN_IN = FUNCTION_IN[2:]


class ProgramGraph(nn.Module):
    def __init__(self, m):
        super().__init__()
        self.m = m.program

    def forward(self, tok_lex, tok_sym, tok_role, node_kind, node_param, node_hover):
        mask = torch.ones_like(tok_lex, dtype=torch.float32)
        perm = torch.arange(MAX_NODES, device=tok_lex.device)[None, :]
        return self.m(tok_lex, tok_sym, tok_role, mask, node_kind, node_param, node_hover, perm)[0]


class FunctionGraph(nn.Module):
    def __init__(self, m):
        super().__init__()
        self.f, self.h = m.function, m.heads

    def forward(self, node_emb, var_node, var_own, var_flags, var_type, snap_cat, snap_seen, rel):
        mask = torch.ones_like(var_node, dtype=torch.float32)
        x = self.f(node_emb, var_node, var_own, var_flags, var_type, snap_cat, snap_seen, mask, rel)
        return self.h(x, mask, rel)


class GCNGraph(nn.Module):
    def __init__(self, m):
        super().__init__()
        self.m = m

    def forward(self, var_own, var_flags, var_type, snap_cat, snap_seen, rel):
        mask = torch.ones_like(var_own, dtype=torch.float32)
        return self.m({"var_own": var_own, "var_flags": var_flags, "var_type": var_type, "snap_cat": snap_cat,
                       "snap_seen": snap_seen, "var_mask": mask, "rel": rel})


def random_inputs(T, N, V, S, seed):
    g = torch.Generator().manual_seed(seed)
    ri = lambda hi, *s: torch.randint(0, hi, s, generator=g)  # noqa: E731
    prog = (ri(LEX_VOCAB, 1, T), ri(N + 1, 1, T) - 1, ri(TOKEN_ROLES, 1, T), ri(5, 1, N), ri(2, 1, N),
            ri(LEX_VOCAB, 1, N, HOVER_LEN))
    fn = (ri(N + 1, 1, V) - 1, ri(2, 1, V), ri(1 << NUM_FLAGS, 1, V), ri(LEX_VOCAB, 1, V, TYPE_LEN),
          torch.stack([ri(n, 1, S, V) for n in CAT_SIZES], -1), ri(2, 1, S, V),
          torch.rand(1, NUM_RELATIONS, V, V, generator=g) * (torch.rand(1, NUM_RELATIONS, V, V, generator=g) < 0.1))
    return prog, fn


def export_gcn(model, out):
    g = GCNGraph(model).eval()
    fn = random_inputs(300, 40, 9, 5, 0)[1][1:]
    path = os.path.join(out, "function.onnx")
    with torch.no_grad():
        torch.onnx.export(g, fn, path, input_names=GCN_IN, output_names=FUNCTION_OUT, opset_version=17, dynamo=False,
                          dynamic_axes={**{k: {1: "V"} for k in GCN_IN[:3] + FUNCTION_OUT},
                                        "target": {1: "V", 2: "V1"}, "snap_cat": {1: "S", 2: "V"},
                                        "snap_seen": {1: "S", 2: "V"}, "rel": {2: "V", 3: "V"}})
    stale = os.path.join(out, "program.onnx")
    if os.path.exists(stale):
        os.remove(stale)
    run = ort.InferenceSession(path, providers=["CPUExecutionProvider"])
    err = 0.0
    for seed, (V, S) in enumerate([(14, 16), (1, 1), (64, 16)], 1):
        fn = random_inputs(10, 3, V, S, seed)[1][1:]
        with torch.no_grad():
            ref = g(*fn)
        outs = run.run(None, {k: v.numpy() for k, v in zip(GCN_IN, fn)})
        err = max(err, *(float(np.abs(a - b.numpy()).max()) for a, b in zip(outs, ref)))
    return err


def main():
    model, out = load(sys.argv[1]), sys.argv[2]
    os.makedirs(out, exist_ok=True)
    if model.c.kind == "gcn":
        err = export_gcn(model, out)
        with open(os.path.join(out, "plan.json"), "w") as f:
            json.dump({"version": VERSION, "kind": "gcn", "d": model.c.d, "layouts": LAYOUTS, "displays": DISPLAYS},
                      f, indent=1)
            f.write("\n")
        print(f"exported to {out}; max |onnx - torch| = {err:.2e}")
        assert err < 1e-2, err
        return
    pg, fg = ProgramGraph(model).eval(), FunctionGraph(model).eval()
    prog, fn = random_inputs(300, 40, 9, 5, 0)
    with torch.no_grad():
        node_emb = pg(*prog)
        torch.onnx.export(pg, prog, os.path.join(out, "program.onnx"), input_names=PROGRAM_IN,
                          output_names=["node_emb"], opset_version=17, dynamo=False,
                          dynamic_axes={**{k: {1: "T"} for k in PROGRAM_IN[:3]}, **{k: {1: "N"} for k in PROGRAM_IN[3:]},
                                        "node_emb": {1: "N"}})
        torch.onnx.export(fg, (node_emb, *fn), os.path.join(out, "function.onnx"), input_names=FUNCTION_IN,
                          output_names=FUNCTION_OUT, opset_version=17, dynamo=False,
                          dynamic_axes={"node_emb": {1: "N"}, **{k: {1: "V"} for k in FUNCTION_IN[1:5] + FUNCTION_OUT},
                                        "target": {1: "V", 2: "V1"}, "snap_cat": {1: "S", 2: "V"},
                                        "snap_seen": {1: "S", 2: "V"}, "rel": {2: "V", 3: "V"}})
    with open(os.path.join(out, "plan.json"), "w") as f:
        json.dump({"version": VERSION, "kind": "bert", "d": model.c.d, "layouts": LAYOUTS, "displays": DISPLAYS},
                  f, indent=1)
        f.write("\n")

    err = 0.0
    run = [ort.InferenceSession(os.path.join(out, n), providers=["CPUExecutionProvider"])
           for n in ("program.onnx", "function.onnx")]
    for seed, (T, N, V, S) in enumerate([(517, 23, 14, 16), (64, 3, 1, 1), (2048, 256, 64, 16)], 1):
        prog, fn = random_inputs(T, N, V, S, seed)
        with torch.no_grad():
            ne = pg(*prog)
            ref = fg(ne, *fn)
        got = run[0].run(None, {k: v.numpy() for k, v in zip(PROGRAM_IN, prog)})[0]
        outs = run[1].run(None, {k: v.numpy() for k, v in zip(FUNCTION_IN, (torch.from_numpy(got), *fn))})
        err = max(err, float(np.abs(got - ne.numpy()).max()),
                  *(float(np.abs(a - b.numpy()).max()) for a, b in zip(outs, ref)))
    size = sum(os.path.getsize(os.path.join(out, n)) for n in os.listdir(out)) / 1e6
    print(f"exported to {out} ({size:.1f} MB); max |onnx - torch| = {err:.2e}")
    assert err < 1e-2, err


if __name__ == "__main__":
    main()
