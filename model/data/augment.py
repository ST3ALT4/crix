#!/usr/bin/env python3
"""
augment.py

Applies label-preserving perturbations to the dataset:
- Variable renaming
- Field order shuffling
- Jittering mutation_count and lsif_refs
"""

import argparse
import json
import random
import re
from typing import Dict, List

RENAME_MAP = {
    "head": ["h", "head_node", "first", "start_node"],
    "curr": ["current", "cur", "p", "ptr", "node"],
    "root": ["rt", "tree_root", "r", "node"],
    "nums": ["arr", "data", "elements", "values"],
    "grid": ["matrix", "mat", "board", "table"],
    "stack": ["st", "s", "stk"],
    "queue": ["q", "que"],
    "map": ["lookup", "dict", "table", "freq"],
}

def augment_sample(sample: Dict[str, str]) -> Dict[str, str]:
    text = sample["input"]
    label = sample["label"]

    tokens = text.split(" ")
    token_dict = {}
    for tok in tokens:
        if ":" in tok:
            k, v = tok.split(":", 1)
            token_dict[k] = v

    # 1. Rename variable
    var_name = token_dict.get("var", "")
    for base, alts in RENAME_MAP.items():
        if base in var_name.lower():
            new_name = random.choice(alts)
            token_dict["var"] = new_name
            break

    # 2. Jitter mutation_count
    if "mutation_count" in token_dict:
        try:
            mc = int(token_dict["mutation_count"])
            token_dict["mutation_count"] = str(max(1, mc + random.randint(-1, 2)))
        except ValueError:
            pass

    # 3. Jitter lsif_refs
    if "lsif_refs" in token_dict:
        try:
            refs = int(token_dict["lsif_refs"])
            token_dict["lsif_refs"] = str(max(1, refs + random.randint(-1, 2)))
        except ValueError:
            pass

    # 4. Shuffle struct fields if present
    if "fields" in token_dict and token_dict["fields"] not in ["[]", ""]:
        f_list = token_dict["fields"].split(",")
        random.shuffle(f_list)
        token_dict["fields"] = ",".join(f_list)

    # Reconstruct
    aug_text = " ".join(f"{k}:{v}" for k, v in token_dict.items())
    return {"input": aug_text, "label": label}

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", default="model/data/dataset.jsonl")
    parser.add_argument("--out", default="model/data/dataset_aug.jsonl")
    parser.add_argument("--copies", type=int, default=1)
    args = parser.parse_args()

    samples = []
    with open(args.input, "r", encoding="utf-8") as f:
        for line in f:
            if line.strip():
                samples.append(json.loads(line))

    augmented = list(samples)
    for _ in range(args.copies):
        for s in samples:
            augmented.append(augment_sample(s))

    with open(args.out, "w", encoding="utf-8") as f:
        for s in augmented:
            f.write(json.dumps(s) + "\n")

    print(f"Augmented {len(samples)} -> {len(augmented)} samples, saved to {args.out}")

if __name__ == "__main__":
    main()
