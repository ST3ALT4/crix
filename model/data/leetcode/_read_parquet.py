"""Run as `python -I _read_parquet.py RAW_DIR OUT_DIR [--inspect]` (by fetch_leetcode.py).
Reads untrusted parquet files only as data; lives outside the raw directory."""
import json
import os
import sys

import pyarrow.parquet as pq

raw, out = sys.argv[1], sys.argv[2]
inspect = "--inspect" in sys.argv


def table(cfg, split):
    return pq.read_table(os.path.join(raw, f"{cfg}_{split}_0000.parquet")).to_pylist()


if inspect:
    for cfg in ("default", "problems"):
        for split in ("train", "test"):
            rows = table(cfg, split)
            print(f"== {cfg}/{split}: {len(rows)} rows, columns {list(rows[0])}")
            print({k: (str(v)[:150]) for k, v in rows[0].items()})
    sys.exit(0)

TAGS = {"Array", "Linked List", "Tree", "Binary Tree", "Binary Search Tree", "Graph", "Stack", "Queue",
        "Heap (Priority Queue)", "Hash Table", "Two Pointers", "Sliding Window", "Binary Search", "Matrix",
        "Monotonic Stack", "Breadth-First Search", "Depth-First Search"}
LANGS = {"C": "c", "C++": "cpp", "Rust": "rust", "Go": "go", "Python": "python"}

ids = {}
for cfg in ("default", "problems"):
    for split in ("train", "test"):
        ids[(cfg, split)] = {int(r["id"]) for r in table(cfg, split)}
for cfg in ("default", "problems"):
    both = ids[(cfg, "train")] & ids[(cfg, "test")]
    print(f"{cfg}: train ids {len(ids[(cfg, 'train')])}, test ids {len(ids[(cfg, 'test')])}, overlap {len(both)}")
    assert not both, f"{cfg}: ids in both splits: {sorted(both)[:10]}"

for split in ("train", "test"):
    n_rows, probs, per_lang = 0, set(), {l: 0 for l in LANGS.values()}
    path = os.path.join(out, f"{split}.jsonl")
    with open(path + ".tmp", "w") as f:
        for r in table("default", split):
            lang = LANGS.get(r["language"])
            tags = list(r["tags"] or [])
            if lang is None or not TAGS.intersection(tags) or not (r["solution"] or "").strip():
                continue
            f.write(json.dumps({"id": int(r["id"]), "title": r["title"], "tags": tags,
                                "description": r["description"], "lang": lang,
                                "approach": r["approach_name"], "solution": r["solution"]}) + "\n")
            n_rows += 1
            probs.add(int(r["id"]))
            per_lang[lang] += 1
    os.replace(path + ".tmp", path)
    print(f"{split}: {n_rows} solutions over {len(probs)} problems -> {path}  {per_lang}")
