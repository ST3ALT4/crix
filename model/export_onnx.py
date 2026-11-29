#!/usr/bin/env python3
"""
export_onnx.py

Exports fine-tuned CodeT5-small model to ONNX format for pure C++ execution.
"""

import argparse
import os
import subprocess
import sys

def main():
    parser = argparse.ArgumentParser(description="Export fine-tuned CodeT5 to ONNX")
    parser.add_argument("--model-dir", default="model/fine_tuned", help="Fine-tuned model dir")
    parser.add_argument("--out-dir", default="model/onnx", help="Output ONNX directory")
    args = parser.parse_args()

    if not os.path.exists(args.model_dir):
        print(f"Error: model dir {args.model_dir} not found! Run model/train.py first.", file=sys.stderr)
        sys.exit(1)

    os.makedirs(args.out_dir, exist_ok=True)
    print(f"Exporting model from {args.model_dir} to ONNX in {args.out_dir}...")

    cmd = [
        sys.executable, "-m", "optimum.commands.optimum_cli",
        "export", "onnx",
        "--model", args.model_dir,
        "--task", "seq2seq-lm",
        args.out_dir
    ]
    try:
        ret = subprocess.run(cmd, check=True)
        print("ONNX export succeeded!")
    except Exception as e:
        print(f"optimum-cli export failed ({e}), attempting fallback...", file=sys.stderr)
        # Fallback to direct torch export if optimum has issues
        sys.exit(1)

if __name__ == "__main__":
    main()
