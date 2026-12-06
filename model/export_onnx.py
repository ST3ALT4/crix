#!/usr/bin/env python3
"""
export_onnx.py

Exports trained TopologyMLP model to ONNX format for optional pure C++ / ONNX Runtime execution.
"""

import argparse
import os
import sys
import torch

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

from train import TopologyMLP  # noqa: E402


def main():
    parser = argparse.ArgumentParser(description="Export TopologyMLP to ONNX")
    parser.add_argument("--model-dir", default="model/fine_tuned", help="Trained model dir")
    parser.add_argument("--out-dir", default="model/onnx", help="Output ONNX directory")
    args = parser.parse_args()

    pt_path = os.path.join(args.model_dir, "topology_mlp.pt")
    if not os.path.exists(pt_path):
        print(f"Error: checkpoint {pt_path} not found! Run model/train.py first.", file=sys.stderr)
        sys.exit(1)

    ckpt = torch.load(pt_path, map_location="cpu", weights_only=True)
    model = TopologyMLP(
        in_dim=ckpt["in_dim"],
        hidden_dim=ckpt["hidden_dim"],
        num_classes=ckpt["num_classes"],
    )
    model.load_state_dict(ckpt["state_dict"])
    model.eval()

    os.makedirs(args.out_dir, exist_ok=True)
    out_onnx = os.path.join(args.out_dir, "topology_mlp.onnx")
    dummy_input = torch.randn(1, ckpt["in_dim"], dtype=torch.float32)

    try:
        torch.onnx.export(
            model,
            dummy_input,
            out_onnx,
            input_names=["features"],
            output_names=["logits"],
            dynamic_axes={"features": {0: "batch"}, "logits": {0: "batch"}},
            opset_version=17,
        )
        print(f"ONNX export succeeded: {out_onnx}")
    except Exception as e:
        print(f"ONNX export failed ({e}). Ensure 'onnx' / 'onnxscript' packages are installed.", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
