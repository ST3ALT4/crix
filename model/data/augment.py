#!/usr/bin/env python3
"""
augment.py

Applies strictly label-preserving perturbations to the name-free 11-token dataset.
Matches the schema emitted by TopologyInferrer::serialize_features().
"""

import argparse
import json
import random
from typing import Dict, List


def parse_tokens(text: str) -> Dict[str, str]:
    token_dict: Dict[str, str] = {}
    for tok in text.split(" "):
        if ":" in tok:
            k, v = tok.split(":", 1)
            token_dict[k] = v
    return token_dict


def format_tokens(token_dict: Dict[str, str]) -> str:
    order = [
        "kind",
        "self_ref_fields",
        "ptr_out_deg",
        "ptr_in_deg",
        "has_cycle",
        "mut_pattern",
        "rec_depth",
        "array_dim",
        "field_count",
        "total_mutations",
        "total_elements",
    ]
    return " ".join(f"{k}:{token_dict[k]}" for k in order if k in token_dict)


def augment_sample(sample: Dict[str, str], rng: random.Random) -> Dict[str, str]:
    toks = parse_tokens(sample["input"])
    label = sample["label"]

    # Jitter total_mutations safely within class invariants
    muts = int(toks.get("total_mutations", "0"))
    min_muts = 3 if label in ("STACK", "QUEUE") else 0
    toks["total_mutations"] = str(max(min_muts, muts + rng.randint(-3, 5)))

    # Jitter total_elements safely
    elems = int(toks.get("total_elements", "0"))
    if label in ("SEQUENCE_1D", "GRID_2D", "BINARY_TREE", "GENERAL_TREE", "GENERAL_GRAPH"):
        min_elems = 1
        if label == "GRID_2D":
            min_elems = 2
        elif label == "GENERAL_TREE":
            min_elems = 3
        elif label == "GENERAL_GRAPH":
            min_elems = 2
        toks["total_elements"] = str(max(min_elems, elems + rng.randint(-2, 8)))
    elif label in ("LINKED_LIST", "STACK", "QUEUE", "HASH_MAP"):
        toks["total_elements"] = str(max(0, elems + rng.randint(-1, 5)))

    # Jitter field_count without breaking self_ref_fields <= field_count
    fc = int(toks.get("field_count", "0"))
    srf = int(toks.get("self_ref_fields", "0"))
    if toks.get("kind") in ("POINTER", "STRUCT") and fc > 0:
        toks["field_count"] = str(max(srf, min(12, fc + rng.randint(-1, 2))))

    # Jitter rec_depth safely without crossing GENERIC_SCALAR <-> RECURSION_TREE boundary
    rd = int(toks.get("rec_depth", "0"))
    if label == "RECURSION_TREE":
        toks["rec_depth"] = str(max(1, rd + rng.randint(-1, 3)))
    elif label != "GENERIC_SCALAR" and rd > 0:
        toks["rec_depth"] = str(max(0, rd + rng.randint(-1, 2)))

    return {"input": format_tokens(toks), "label": label}


def main():
    parser = argparse.ArgumentParser(description="Augment name-free DSA topology dataset")
    parser.add_argument("--input", default="model/data/dataset.jsonl")
    parser.add_argument("--out", default="model/data/dataset_aug.jsonl")
    parser.add_argument("--copies", type=int, default=1)
    parser.add_argument("--seed", type=int, default=42)
    args = parser.parse_args()

    rng = random.Random(args.seed)
    samples: List[Dict[str, str]] = []
    with open(args.input, "r", encoding="utf-8") as f:
        for line in f:
            if line.strip():
                samples.append(json.loads(line))

    seen = {s["input"] for s in samples}
    augmented = list(samples)
    for _ in range(args.copies):
        for s in samples:
            aug = augment_sample(s, rng)
            if aug["input"] not in seen:
                seen.add(aug["input"])
                augmented.append(aug)

    rng.shuffle(augmented)
    with open(args.out, "w", encoding="utf-8") as f:
        for s in augmented:
            f.write(json.dumps(s) + "\n")

    print(f"Augmented {len(samples)} -> {len(augmented)} unique samples, saved to {args.out}")


if __name__ == "__main__":
    main()
