#!/usr/bin/env python3
"""
generate_dataset.py

Generates a balanced, schema-exact name-free dataset for CRIX DSA topology
classification across all 11 DSATopology classes.
Zero variable names, zero field names, zero type names.
Matches TopologyInferrer::serialize_features() in src/runtime/topology_inferrer.cpp.
"""

import argparse
import json
import os
import random
from typing import Dict, List, Optional

TOPOLOGY_CLASSES = [
    "GENERIC_SCALAR",
    "SEQUENCE_1D",
    "GRID_2D",
    "LINKED_LIST",
    "BINARY_TREE",
    "GENERAL_TREE",
    "GENERAL_GRAPH",
    "RECURSION_TREE",
    "STACK",
    "QUEUE",
    "HASH_MAP",
]


def format_features(
    kind: str,
    self_ref_fields: int,
    ptr_out_deg: int,
    ptr_in_deg: int,
    has_cycle: int,
    mut_pattern: str,
    rec_depth: int,
    array_dim: int,
    field_count: int,
    total_mutations: int,
    total_elements: int,
) -> str:
    return (
        f"kind:{kind} "
        f"self_ref_fields:{self_ref_fields} "
        f"ptr_out_deg:{ptr_out_deg} "
        f"ptr_in_deg:{ptr_in_deg} "
        f"has_cycle:{has_cycle} "
        f"mut_pattern:{mut_pattern} "
        f"rec_depth:{rec_depth} "
        f"array_dim:{array_dim} "
        f"field_count:{field_count} "
        f"total_mutations:{total_mutations} "
        f"total_elements:{total_elements}"
    )


def sample_for_class(label: str, rng: random.Random) -> str:
    if label == "GENERIC_SCALAR":
        kind = rng.choices(["PRIMITIVE", "POINTER", "OTHER"], weights=[0.7, 0.2, 0.1])[0]
        field_count = 0 if kind != "OTHER" else rng.randint(0, 2)
        total_mutations = rng.choice([0, 1, 2, rng.randint(1, 25)])
        total_elements = 0 if kind == "PRIMITIVE" else rng.choice([0, 1])
        return format_features(
            kind=kind,
            self_ref_fields=0,
            ptr_out_deg=0,
            ptr_in_deg=0,
            has_cycle=0,
            mut_pattern="NONE",
            rec_depth=0,
            array_dim=0,
            field_count=field_count,
            total_mutations=total_mutations,
            total_elements=total_elements,
        )

    if label == "SEQUENCE_1D":
        mut_pattern = rng.choices(["NONE", "CONVERGING", "RANDOM"], weights=[0.5, 0.25, 0.25])[0]
        total_elements = rng.choice([rng.randint(1, 16), rng.randint(17, 128), rng.randint(129, 1000)])
        total_mutations = (
            rng.randint(0, 10)
            if mut_pattern == "NONE"
            else rng.randint(1, max(3, min(200, total_elements * 4)))
        )
        rec_depth = rng.choices([0, rng.randint(1, 6)], weights=[0.8, 0.2])[0]
        return format_features(
            kind="ARRAY",
            self_ref_fields=0,
            ptr_out_deg=0,
            ptr_in_deg=0,
            has_cycle=0,
            mut_pattern=mut_pattern,
            rec_depth=rec_depth,
            array_dim=1,
            field_count=rng.choices([0, rng.randint(1, 3)], weights=[0.85, 0.15])[0],
            total_mutations=total_mutations,
            total_elements=total_elements,
        )

    if label == "GRID_2D":
        mut_pattern = rng.choices(["STRIDED_2D", "NONE", "RANDOM"], weights=[0.7, 0.2, 0.1])[0]
        rows = rng.randint(2, 32)
        return format_features(
            kind="ARRAY",
            self_ref_fields=0,
            ptr_out_deg=0,
            ptr_in_deg=0,
            has_cycle=0,
            mut_pattern=mut_pattern,
            rec_depth=rng.choices([0, rng.randint(1, 5)], weights=[0.8, 0.2])[0],
            array_dim=2,
            field_count=0,
            total_mutations=rng.randint(0, 150),
            total_elements=rows,
        )

    if label == "LINKED_LIST":
        kind = rng.choices(["POINTER", "STRUCT"], weights=[0.75, 0.25])[0]
        has_cycle = rng.choices([0, 1], weights=[0.7, 0.3])[0]
        # Singly linked list (cyclic or acyclic) has 1 self-ref field and out-degree 0 or 1;
        # cyclic tail merges into an existing node giving in-degree 2.
        if has_cycle == 0:
            self_ref_fields = rng.choices([1, 0], weights=[0.9, 0.1])[0]
            ptr_out_deg = 1 if self_ref_fields == 0 else rng.choices([1, 0], weights=[0.85, 0.15])[0]
            ptr_in_deg = 1 if ptr_out_deg > 0 else 0
        else:
            # Include cyclic singly linked lists (out=1, in=2) and doubly-linked lists (self_ref=2, out=2, in=2)
            if rng.random() < 0.75:
                self_ref_fields = 1
                ptr_out_deg = 1
                ptr_in_deg = rng.randint(1, 3)
            else:
                self_ref_fields = 2
                ptr_out_deg = 2
                ptr_in_deg = 2
        field_count = rng.randint(max(2, self_ref_fields + 1), 5)
        nodes = rng.randint(1, 30) if ptr_out_deg > 0 else rng.choice([0, 1])
        return format_features(
            kind=kind,
            self_ref_fields=self_ref_fields,
            ptr_out_deg=ptr_out_deg,
            ptr_in_deg=ptr_in_deg,
            has_cycle=has_cycle,
            mut_pattern="NONE",
            rec_depth=rng.choices([0, rng.randint(1, 6)], weights=[0.8, 0.2])[0],
            array_dim=0,
            field_count=field_count,
            total_mutations=rng.randint(0, 40),
            total_elements=nodes,
        )

    if label == "BINARY_TREE":
        kind = rng.choices(["POINTER", "STRUCT"], weights=[0.75, 0.25])[0]
        # Binary tree: 2 self-ref fields (or 3 with parent pointer), out-degree 1..2, in-degree <=1, acyclic
        self_ref_fields = rng.choices([2, 3, 0], weights=[0.8, 0.1, 0.1])[0]
        ptr_out_deg = 2 if self_ref_fields == 0 else rng.choices([2, 1], weights=[0.8, 0.2])[0]
        ptr_in_deg = rng.choices([1, 0], weights=[0.85, 0.15])[0]
        field_count = rng.randint(max(2, self_ref_fields + 1), 6)
        nodes = rng.randint(2, 64)
        return format_features(
            kind=kind,
            self_ref_fields=self_ref_fields,
            ptr_out_deg=ptr_out_deg,
            ptr_in_deg=ptr_in_deg,
            has_cycle=0,
            mut_pattern="NONE",
            rec_depth=rng.choices([0, rng.randint(1, 10)], weights=[0.6, 0.4])[0],
            array_dim=0,
            field_count=field_count,
            total_mutations=rng.randint(0, 40),
            total_elements=nodes,
        )

    if label == "GENERAL_TREE":
        kind = rng.choices(["POINTER", "STRUCT"], weights=[0.65, 0.35])[0]
        ptr_out_deg = rng.randint(3, 16)
        self_ref_fields = rng.choice([0, ptr_out_deg, rng.randint(3, 8)])
        ptr_in_deg = rng.choices([1, 0], weights=[0.9, 0.1])[0]
        field_count = rng.randint(2, 10)
        nodes = rng.randint(4, 80)
        return format_features(
            kind=kind,
            self_ref_fields=self_ref_fields,
            ptr_out_deg=ptr_out_deg,
            ptr_in_deg=ptr_in_deg,
            has_cycle=0,
            mut_pattern="NONE",
            rec_depth=rng.choices([0, rng.randint(1, 8)], weights=[0.65, 0.35])[0],
            array_dim=0,
            field_count=field_count,
            total_mutations=rng.randint(0, 50),
            total_elements=nodes,
        )

    if label == "GENERAL_GRAPH":
        kind = rng.choices(["POINTER", "STRUCT"], weights=[0.7, 0.3])[0]
        # Cyclic multi-branch graph or cyclic non-linked-list graph
        if rng.random() < 0.7:
            ptr_out_deg = rng.randint(3, 16)
            ptr_in_deg = rng.randint(1, 12)
            self_ref_fields = rng.choice([0, 1, rng.randint(2, 6)])
        else:
            ptr_out_deg = 2
            ptr_in_deg = rng.randint(1, 6)
            self_ref_fields = rng.choice([0, 1, 3, 4])
        field_count = rng.randint(1, 8)
        nodes = rng.randint(3, 80)
        return format_features(
            kind=kind,
            self_ref_fields=self_ref_fields,
            ptr_out_deg=ptr_out_deg,
            ptr_in_deg=ptr_in_deg,
            has_cycle=1,
            mut_pattern="NONE",
            rec_depth=rng.choices([0, rng.randint(1, 10)], weights=[0.7, 0.3])[0],
            array_dim=0,
            field_count=field_count,
            total_mutations=rng.randint(0, 60),
            total_elements=nodes,
        )

    if label == "RECURSION_TREE":
        kind = rng.choices(["PRIMITIVE", "POINTER", "OTHER"], weights=[0.65, 0.25, 0.1])[0]
        return format_features(
            kind=kind,
            self_ref_fields=0,
            ptr_out_deg=0,
            ptr_in_deg=0,
            has_cycle=0,
            mut_pattern="NONE",
            rec_depth=rng.randint(1, 25),
            array_dim=0,
            field_count=0,
            total_mutations=rng.randint(0, 60),
            total_elements=0 if kind != "OTHER" else rng.choice([0, 1]),
        )

    if label == "STACK":
        kind = rng.choices(["ARRAY", "STRUCT"], weights=[0.75, 0.25])[0]
        array_dim = 1 if kind == "ARRAY" else 0
        total_elements = rng.randint(1, 128) if kind == "ARRAY" else rng.randint(0, 10)
        return format_features(
            kind=kind,
            self_ref_fields=0,
            ptr_out_deg=0,
            ptr_in_deg=0,
            has_cycle=0,
            mut_pattern="LIFO",
            rec_depth=rng.choices([0, rng.randint(1, 5)], weights=[0.85, 0.15])[0],
            array_dim=array_dim,
            field_count=0 if kind == "ARRAY" else rng.randint(1, 4),
            total_mutations=rng.randint(3, 120),
            total_elements=total_elements,
        )

    if label == "QUEUE":
        kind = rng.choices(["ARRAY", "STRUCT"], weights=[0.75, 0.25])[0]
        array_dim = 1 if kind == "ARRAY" else 0
        total_elements = rng.randint(1, 128) if kind == "ARRAY" else rng.randint(0, 10)
        return format_features(
            kind=kind,
            self_ref_fields=0,
            ptr_out_deg=0,
            ptr_in_deg=0,
            has_cycle=0,
            mut_pattern="FIFO",
            rec_depth=rng.choices([0, rng.randint(1, 5)], weights=[0.85, 0.15])[0],
            array_dim=array_dim,
            field_count=0 if kind == "ARRAY" else rng.randint(1, 4),
            total_mutations=rng.randint(3, 120),
            total_elements=total_elements,
        )

    if label == "HASH_MAP":
        mut_pattern = rng.choices(["NONE", "RANDOM"], weights=[0.75, 0.25])[0]
        field_count = rng.randint(0, 8)
        return format_features(
            kind="STRUCT",
            self_ref_fields=0,
            ptr_out_deg=0,
            ptr_in_deg=0,
            has_cycle=0,
            mut_pattern=mut_pattern,
            rec_depth=rng.choices([0, rng.randint(1, 4)], weights=[0.85, 0.15])[0],
            array_dim=0,
            field_count=field_count,
            total_mutations=rng.randint(0, 80),
            total_elements=rng.choice([0, field_count, rng.randint(1, 128)]),
        )

    raise ValueError(f"Unknown label: {label}")


def generate_dataset(samples_per_class: int, seed: int) -> List[Dict[str, str]]:
    rng = random.Random(seed)
    seen_inputs = set()
    samples: List[Dict[str, str]] = []

    for label in TOPOLOGY_CLASSES:
        count = 0
        attempts = 0
        max_attempts = samples_per_class * 20
        while count < samples_per_class and attempts < max_attempts:
            attempts += 1
            feat = sample_for_class(label, rng)
            if feat in seen_inputs:
                continue
            seen_inputs.add(feat)
            samples.append({"input": feat, "label": label})
            count += 1

    rng.shuffle(samples)
    return samples


def main():
    parser = argparse.ArgumentParser(description="Generate balanced name-free DSA topology dataset")
    parser.add_argument("--out", default="model/data/dataset.jsonl", help="Output JSONL path")
    parser.add_argument("--samples-per-class", type=int, default=400, help="Unique samples per class")
    parser.add_argument("--seed", type=int, default=42, help="Random seed")
    args = parser.parse_args()

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    samples = generate_dataset(args.samples_per_class, args.seed)

    dist: Dict[str, int] = {}
    for s in samples:
        dist[s["label"]] = dist.get(s["label"], 0) + 1

    print(f"Generated {len(samples)} unique name-free samples:")
    for k, v in sorted(dist.items()):
        print(f"  {k:16s}: {v:5d} ({v / len(samples) * 100:.1f}%)")

    with open(args.out, "w", encoding="utf-8") as f:
        for s in samples:
            f.write(json.dumps(s) + "\n")

    print(f"Saved dataset to {args.out}")


if __name__ == "__main__":
    main()
