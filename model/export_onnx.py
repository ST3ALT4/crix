#!/usr/bin/env python3
"""
export_onnx.py

Exports trained TopologyMLP and RoleMLP models + normalization stats to ONNX format
for pure C++ / ONNX Runtime execution (per-language and generalized fallback).
"""

import argparse
import json
import os
import sys
import torch

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

from train import TopologyMLP  # noqa: E402


# Both TopologyMLP and RoleMLP checkpoints use the TopologyMLP architecture.
def export_model(pt_path: str, out_onnx: str, input_name: str = "features", output_name: str = "logits"):
    ckpt = torch.load(pt_path, map_location="cpu", weights_only=True)
    model = TopologyMLP(
        in_dim=ckpt["in_dim"],
        hidden_dim=ckpt["hidden_dim"],
        num_classes=ckpt["num_classes"],
    )
    model.load_state_dict(ckpt["state_dict"])
    model.eval()

    dummy_input = torch.randn(1, ckpt["in_dim"], dtype=torch.float32)
    torch.onnx.export(
        model,
        dummy_input,
        out_onnx,
        input_names=[input_name],
        output_names=[output_name],
        dynamic_axes={input_name: {0: "batch"}, output_name: {0: "batch"}},
        opset_version=17,
    )
    print(f"ONNX export succeeded: {out_onnx}")


def main():
    parser = argparse.ArgumentParser(description="Export TopologyMLP & RoleMLP to ONNX")
    parser.add_argument("--model-dir", default="model/fine_tuned", help="Trained model dir")
    parser.add_argument("--out-dir", default="",
                        help="Output ONNX directory (default: model/onnx/<lang or general>)")
    parser.add_argument("--lang", default="", help="Optional language subdir (e.g. python, go, java, cpp)")
    args = parser.parse_args()

    model_dir = os.path.join(args.model_dir, args.lang) if args.lang else args.model_dir
    out_dir = args.out_dir or os.path.join("model/onnx", args.lang or "general")
    os.makedirs(out_dir, exist_ok=True)

    topo_pt = os.path.join(model_dir, "topology_mlp.pt")
    if not os.path.exists(topo_pt):
        print(f"Error: checkpoint {topo_pt} not found! Run model/train.py first.", file=sys.stderr)
        sys.exit(1)

    export_model(topo_pt, os.path.join(out_dir, "topology_mlp.onnx"))

    role_pt = os.path.join(model_dir, "role_mlp.pt")
    if os.path.exists(role_pt):
        export_model(role_pt, os.path.join(out_dir, "role_mlp.onnx"))

    # Copy normalization stats & labels for C++ ONNX Runtime
    stats = {}
    for key, cfg_name in [("topology", "config.json"), ("role", "role_config.json")]:
        cfg_path = os.path.join(model_dir, cfg_name)
        if os.path.exists(cfg_path):
            with open(cfg_path, "r", encoding="utf-8") as f:
                cfg = json.load(f)
            stats[key] = {
                "labels": cfg["labels"],
                "mean": cfg["mean"],
                "std": cfg["std"],
            }
    with open(os.path.join(out_dir, "norm_stats.json"), "w", encoding="utf-8") as f:
        json.dump(stats, f, indent=2)
    print(f"Wrote normalization stats: {os.path.join(out_dir, 'norm_stats.json')}")


if __name__ == "__main__":
    main()
