#!/usr/bin/env python3
"""Download doocs-leetcode-solutions from Hugging Face and write per-split JSONL.

Downloads into data/raw/ (a fresh directory; untrusted). Parquet reading is
done by a `python3 -I` child script (_read_parquet.py) that lives outside it.

  python3 fetch_leetcode.py [--inspect]
"""
import argparse
import json
import os
import subprocess
import sys
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
RAW = os.path.join(HERE, "data", "raw")
OUT = os.path.join(HERE, "data")
BASE = "https://huggingface.co/datasets/olegshulyakov/doocs-leetcode-solutions/resolve/main/"
VENV_PY = os.path.join(os.path.abspath(os.path.join(HERE, "..", "..", "..")), ".venv", "bin", "python")  # has pyarrow
FILES = [f"{cfg}/{split}/0000.parquet" for cfg in ("default", "problems") for split in ("train", "test")]


def download() -> None:
    os.makedirs(RAW, exist_ok=True)
    for rel in FILES:
        dst = os.path.join(RAW, rel.replace("/", "_"))
        if os.path.exists(dst) and os.path.getsize(dst) > 0:
            continue
        print(f"downloading {rel}")
        with urllib.request.urlopen(BASE + rel, timeout=120) as r, open(dst + ".part", "wb") as f:
            f.write(r.read())
        os.replace(dst + ".part", dst)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--inspect", action="store_true", help="print columns and a sample row, then exit")
    args = ap.parse_args()
    download()
    reader = os.path.join(HERE, "_read_parquet.py")
    cmd = [VENV_PY, "-I", reader, RAW, OUT] + (["--inspect"] if args.inspect else [])
    subprocess.run(cmd, check=True, cwd=HERE)


if __name__ == "__main__":
    main()
