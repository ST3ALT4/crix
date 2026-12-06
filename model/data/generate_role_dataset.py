#!/usr/bin/env python3
"""
generate_role_dataset.py

Generates a balanced, schema-exact name-free dataset for RoleMLP training.
Each sample pairs topology features (11 tokens) + relational role features (10 tokens)
with one of 5 variable roles:
  PRIMARY_ROOT, TRAVERSAL_CURSOR, INDEX_CURSOR, WINDOW_BOUND, SCRATCH_OR_ACCUM
"""

import argparse
import json
import os
import random
import sys
from typing import Dict, List

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
MODEL_DIR = os.path.dirname(SCRIPT_DIR)
if MODEL_DIR not in sys.path:
    sys.path.insert(0, MODEL_DIR)

from features import VALID_ROLES  # noqa: E402
from data.generate_dataset import format_features, sample_for_class  # noqa: E402


def format_role_features(
    is_composite: int,
    reachable_nodes: int,
    same_type_as_primary: int,
    addr_in_primary_subgraph: int,
    ptr_reassigned_steps: int,
    in_array_bounds: int,
    int_value_changes: int,
    monotonic_with_partner: int,
    step_persistence: int,
    mutation_ratio: int,
) -> str:
    return (
        f"is_composite:{is_composite} "
        f"reachable_nodes:{reachable_nodes} "
        f"same_type_as_primary:{same_type_as_primary} "
        f"addr_in_primary_subgraph:{addr_in_primary_subgraph} "
        f"ptr_reassigned_steps:{ptr_reassigned_steps} "
        f"in_array_bounds:{in_array_bounds} "
        f"int_value_changes:{int_value_changes} "
        f"monotonic_with_partner:{monotonic_with_partner} "
        f"step_persistence:{step_persistence} "
        f"mutation_ratio:{mutation_ratio}"
    )


def sample_role(role: str, rng: random.Random) -> Dict[str, str]:
    if role == "PRIMARY_ROOT":
        topo_cls = rng.choices(
            [
                "SEQUENCE_1D",
                "GRID_2D",
                "LINKED_LIST",
                "BINARY_TREE",
                "GENERAL_TREE",
                "GENERAL_GRAPH",
                "STACK",
                "QUEUE",
                "HASH_MAP",
            ],
            weights=[0.20, 0.10, 0.18, 0.18, 0.08, 0.08, 0.06, 0.06, 0.06],
        )[0]
        topo_feat = sample_for_class(topo_cls, rng)
        reach = rng.randint(2, 64) if topo_cls != "HASH_MAP" else rng.randint(0, 32)
        is_comp = 1
        same_t = 1 if topo_cls in ("LINKED_LIST", "BINARY_TREE", "GENERAL_TREE", "GENERAL_GRAPH") else 0
        # Primary root is NOT strictly inside another superset subgraph; root address rarely changes
        ptr_re = rng.choices([0, 1], weights=[0.85, 0.15])[0]
        role_feat = format_role_features(
            is_composite=is_comp,
            reachable_nodes=reach,
            same_type_as_primary=same_t,
            addr_in_primary_subgraph=0,
            ptr_reassigned_steps=ptr_re,
            in_array_bounds=0,
            int_value_changes=0,
            monotonic_with_partner=0,
            step_persistence=rng.randint(30, 100),
            mutation_ratio=rng.randint(0, 60),
        )
        return {"topo_input": topo_feat, "role_input": role_feat, "label": role}

    if role == "TRAVERSAL_CURSOR":
        topo_cls = rng.choices(
            ["LINKED_LIST", "BINARY_TREE", "GENERAL_TREE", "GENERAL_GRAPH"],
            weights=[0.50, 0.30, 0.10, 0.10],
        )[0]
        topo_feat = sample_for_class(topo_cls, rng)
        # Cursor points inside primary structure's subgraph and/or moves across nodes
        in_sub = rng.choices([1, 0], weights=[0.85, 0.15])[0]
        ptr_re = rng.randint(1, 20) if in_sub == 0 else rng.randint(0, 20)
        reach = rng.randint(0, 8)
        role_feat = format_role_features(
            is_composite=rng.choices([1, 0], weights=[0.7, 0.3])[0],
            reachable_nodes=reach,
            same_type_as_primary=1,
            addr_in_primary_subgraph=in_sub,
            ptr_reassigned_steps=ptr_re,
            in_array_bounds=0,
            int_value_changes=0,
            monotonic_with_partner=0,
            step_persistence=rng.randint(15, 95),
            mutation_ratio=rng.randint(5, 80),
        )
        return {"topo_input": topo_feat, "role_input": role_feat, "label": role}

    if role == "INDEX_CURSOR":
        topo_cls = rng.choices(["GENERIC_SCALAR", "RECURSION_TREE"], weights=[0.85, 0.15])[0]
        if topo_cls == "GENERIC_SCALAR":
            topo_feat = format_features(
                kind="PRIMITIVE",
                self_ref_fields=0,
                ptr_out_deg=0,
                ptr_in_deg=0,
                has_cycle=0,
                mut_pattern="NONE",
                rec_depth=0,
                array_dim=0,
                field_count=0,
                total_mutations=rng.randint(1, 40),
                total_elements=0,
            )
        else:
            topo_feat = sample_for_class("RECURSION_TREE", rng)
        role_feat = format_role_features(
            is_composite=0,
            reachable_nodes=0,
            same_type_as_primary=0,
            addr_in_primary_subgraph=0,
            ptr_reassigned_steps=0,
            in_array_bounds=1,
            int_value_changes=rng.randint(1, 40),
            monotonic_with_partner=0,
            step_persistence=rng.randint(10, 100),
            mutation_ratio=rng.randint(5, 90),
        )
        return {"topo_input": topo_feat, "role_input": role_feat, "label": role}

    if role == "WINDOW_BOUND":
        topo_cls = rng.choices(["GENERIC_SCALAR", "RECURSION_TREE"], weights=[0.85, 0.15])[0]
        if topo_cls == "GENERIC_SCALAR":
            topo_feat = format_features(
                kind="PRIMITIVE",
                self_ref_fields=0,
                ptr_out_deg=0,
                ptr_in_deg=0,
                has_cycle=0,
                mut_pattern="NONE",
                rec_depth=0,
                array_dim=0,
                field_count=0,
                total_mutations=rng.randint(1, 30),
                total_elements=0,
            )
        else:
            topo_feat = sample_for_class("RECURSION_TREE", rng)
        role_feat = format_role_features(
            is_composite=0,
            reachable_nodes=0,
            same_type_as_primary=0,
            addr_in_primary_subgraph=0,
            ptr_reassigned_steps=0,
            in_array_bounds=1,
            int_value_changes=rng.randint(0, 20),
            monotonic_with_partner=1,
            step_persistence=rng.randint(15, 100),
            mutation_ratio=rng.randint(0, 70),
        )
        return {"topo_input": topo_feat, "role_input": role_feat, "label": role}

    if role == "SCRATCH_OR_ACCUM":
        topo_cls = rng.choices(["GENERIC_SCALAR", "RECURSION_TREE"], weights=[0.85, 0.15])[0]
        topo_feat = sample_for_class(topo_cls, rng)
        # Either out of array bounds, constant (int_value_changes=0), or non-array scalar
        sub_case = rng.random()
        if sub_case < 0.55:
            in_bnd = 0
            int_chg = rng.randint(0, 30)
        else:
            # Constant parameter like n/size/target that happens to fall in [0, len-1]
            in_bnd = 1
            int_chg = 0
        role_feat = format_role_features(
            is_composite=0,
            reachable_nodes=0,
            same_type_as_primary=0,
            addr_in_primary_subgraph=0,
            ptr_reassigned_steps=0,
            in_array_bounds=in_bnd,
            int_value_changes=int_chg,
            monotonic_with_partner=0,
            step_persistence=rng.randint(10, 100),
            mutation_ratio=0 if int_chg == 0 else rng.randint(1, 50),
        )
        return {"topo_input": topo_feat, "role_input": role_feat, "label": role}

    raise ValueError(f"Unknown role: {role}")


def generate_role_dataset(samples_per_role: int, seed: int) -> List[Dict[str, str]]:
    rng = random.Random(seed)
    seen = set()
    rows: List[Dict[str, str]] = []

    for role in VALID_ROLES:
        count = 0
        attempts = 0
        max_attempts = samples_per_role * 20
        while count < samples_per_role and attempts < max_attempts:
            attempts += 1
            row = sample_role(role, rng)
            key = (row["topo_input"], row["role_input"])
            if key in seen:
                continue
            seen.add(key)
            rows.append(row)
            count += 1

    rng.shuffle(rows)
    return rows


def main():
    parser = argparse.ArgumentParser(description="Generate name-free RoleMLP dataset")
    parser.add_argument("--out", default="model/data/role_dataset.jsonl")
    parser.add_argument("--samples-per-role", type=int, default=600)
    parser.add_argument("--seed", type=int, default=42)
    args = parser.parse_args()

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    rows = generate_role_dataset(args.samples_per_role, args.seed)

    dist: Dict[str, int] = {}
    for r in rows:
        dist[r["label"]] = dist.get(r["label"], 0) + 1

    print(f"Generated {len(rows)} unique role samples:")
    for k, v in sorted(dist.items()):
        print(f"  {k:18s}: {v:5d} ({v / len(rows) * 100:.1f}%)")

    with open(args.out, "w", encoding="utf-8") as f:
        for r in rows:
            f.write(json.dumps(r) + "\n")

    print(f"Saved role dataset to {args.out}")


if __name__ == "__main__":
    main()
