#!/usr/bin/env python3
"""
eval.py

Evaluates TopologyMLP and RoleMLP on held-out deduplicated test splits and a
suite of boundary/edge-case runtime probes (including multi-variable step tracking).
"""

import argparse
import os
import sys
import numpy as np

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

from features import (  # noqa: E402
    LABEL_TO_IDX,
    ROLE_TO_IDX,
    VALID_LABELS,
    VALID_ROLES,
    encode_role_features,
)
from numpy_engine import CrixInferenceEngine  # noqa: E402
from train import (  # noqa: E402
    compute_macro_f1,
    load_deduplicated_dataset,
    load_deduplicated_role_dataset,
    stratified_split,
)

EDGE_CASE_PROBES = [
    (
        "scalar_int",
        "kind:PRIMITIVE self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:NONE rec_depth:0 array_dim:0 field_count:0 total_mutations:1 total_elements:0",
        "GENERIC_SCALAR",
    ),
    (
        "scalar_pointer_swap",
        "kind:POINTER self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:NONE rec_depth:0 array_dim:0 field_count:0 total_mutations:2 total_elements:0",
        "GENERIC_SCALAR",
    ),
    (
        "array_1d_binary_search",
        "kind:ARRAY self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:CONVERGING rec_depth:0 array_dim:1 field_count:0 total_mutations:1 total_elements:8",
        "SEQUENCE_1D",
    ),
    (
        "array_1d_sort",
        "kind:ARRAY self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:RANDOM rec_depth:0 array_dim:1 field_count:0 total_mutations:12 total_elements:10",
        "SEQUENCE_1D",
    ),
    (
        "grid_2d_matrix",
        "kind:ARRAY self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:STRIDED_2D rec_depth:0 array_dim:2 field_count:0 total_mutations:6 total_elements:5",
        "GRID_2D",
    ),
    (
        "singly_linked_list",
        "kind:POINTER self_ref_fields:1 ptr_out_deg:1 ptr_in_deg:1 has_cycle:0 mut_pattern:NONE rec_depth:0 array_dim:0 field_count:2 total_mutations:1 total_elements:3",
        "LINKED_LIST",
    ),
    (
        "cyclic_linked_list_lc141",
        "kind:POINTER self_ref_fields:1 ptr_out_deg:1 ptr_in_deg:2 has_cycle:1 mut_pattern:NONE rec_depth:0 array_dim:0 field_count:2 total_mutations:2 total_elements:4",
        "LINKED_LIST",
    ),
    (
        "binary_tree_bst",
        "kind:POINTER self_ref_fields:2 ptr_out_deg:2 ptr_in_deg:1 has_cycle:0 mut_pattern:NONE rec_depth:0 array_dim:0 field_count:3 total_mutations:0 total_elements:5",
        "BINARY_TREE",
    ),
    (
        "general_nary_tree",
        "kind:POINTER self_ref_fields:0 ptr_out_deg:4 ptr_in_deg:1 has_cycle:0 mut_pattern:NONE rec_depth:0 array_dim:0 field_count:2 total_mutations:0 total_elements:7",
        "GENERAL_TREE",
    ),
    (
        "general_cyclic_graph",
        "kind:POINTER self_ref_fields:0 ptr_out_deg:4 ptr_in_deg:2 has_cycle:1 mut_pattern:NONE rec_depth:0 array_dim:0 field_count:2 total_mutations:0 total_elements:6",
        "GENERAL_GRAPH",
    ),
    (
        "recursion_factorial_depth4",
        "kind:PRIMITIVE self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:NONE rec_depth:4 array_dim:0 field_count:0 total_mutations:5 total_elements:0",
        "RECURSION_TREE",
    ),
    (
        "recursion_quicksort_ptr",
        "kind:POINTER self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:NONE rec_depth:2 array_dim:0 field_count:0 total_mutations:3 total_elements:0",
        "RECURSION_TREE",
    ),
    (
        "stack_lifo",
        "kind:ARRAY self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:LIFO rec_depth:0 array_dim:1 field_count:0 total_mutations:8 total_elements:5",
        "STACK",
    ),
    (
        "queue_fifo",
        "kind:ARRAY self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:FIFO rec_depth:0 array_dim:1 field_count:0 total_mutations:8 total_elements:5",
        "QUEUE",
    ),
    (
        "hash_map_struct",
        "kind:STRUCT self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:NONE rec_depth:0 array_dim:0 field_count:3 total_mutations:4 total_elements:3",
        "HASH_MAP",
    ),
]

STEP_TRACKING_PROBES = [
    (
        "obfuscated_linked_list_step",
        [
            {
                "id": 0,  # obfuscated 'first'
                "features": "kind:POINTER self_ref_fields:1 ptr_out_deg:1 ptr_in_deg:1 has_cycle:0 mut_pattern:NONE rec_depth:0 array_dim:0 field_count:2 total_mutations:1 total_elements:3",
                "role_features": "is_composite:1 reachable_nodes:3 same_type_as_primary:1 addr_in_primary_subgraph:0 ptr_reassigned_steps:0 in_array_bounds:0 int_value_changes:0 monotonic_with_partner:0 step_persistence:100 mutation_ratio:5",
            },
            {
                "id": 1,  # obfuscated 'cur'
                "features": "kind:POINTER self_ref_fields:1 ptr_out_deg:1 ptr_in_deg:1 has_cycle:0 mut_pattern:NONE rec_depth:0 array_dim:0 field_count:2 total_mutations:3 total_elements:2",
                "role_features": "is_composite:1 reachable_nodes:2 same_type_as_primary:1 addr_in_primary_subgraph:1 ptr_reassigned_steps:3 in_array_bounds:0 int_value_changes:0 monotonic_with_partner:0 step_persistence:70 mutation_ratio:30",
            },
            {
                "id": 2,  # obfuscated 'acc'
                "features": "kind:PRIMITIVE self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:NONE rec_depth:0 array_dim:0 field_count:0 total_mutations:3 total_elements:0",
                "role_features": "is_composite:0 reachable_nodes:0 same_type_as_primary:0 addr_in_primary_subgraph:0 ptr_reassigned_steps:0 in_array_bounds:0 int_value_changes:3 monotonic_with_partner:0 step_persistence:70 mutation_ratio:30",
            },
        ],
        0,
        ["PRIMARY_ROOT", "TRAVERSAL_CURSOR", "SCRATCH_OR_ACCUM"],
    ),
    (
        "binary_search_step",
        [
            {
                "id": 0,  # array
                "features": "kind:ARRAY self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:CONVERGING rec_depth:0 array_dim:1 field_count:0 total_mutations:1 total_elements:8",
                "role_features": "is_composite:1 reachable_nodes:8 same_type_as_primary:0 addr_in_primary_subgraph:0 ptr_reassigned_steps:0 in_array_bounds:0 int_value_changes:0 monotonic_with_partner:0 step_persistence:100 mutation_ratio:5",
            },
            {
                "id": 1,  # left
                "features": "kind:PRIMITIVE self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:NONE rec_depth:0 array_dim:0 field_count:0 total_mutations:2 total_elements:0",
                "role_features": "is_composite:0 reachable_nodes:0 same_type_as_primary:0 addr_in_primary_subgraph:0 ptr_reassigned_steps:0 in_array_bounds:1 int_value_changes:2 monotonic_with_partner:1 step_persistence:90 mutation_ratio:20",
            },
            {
                "id": 2,  # right
                "features": "kind:PRIMITIVE self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:NONE rec_depth:0 array_dim:0 field_count:0 total_mutations:2 total_elements:0",
                "role_features": "is_composite:0 reachable_nodes:0 same_type_as_primary:0 addr_in_primary_subgraph:0 ptr_reassigned_steps:0 in_array_bounds:1 int_value_changes:2 monotonic_with_partner:1 step_persistence:90 mutation_ratio:20",
            },
            {
                "id": 3,  # mid
                "features": "kind:PRIMITIVE self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:NONE rec_depth:0 array_dim:0 field_count:0 total_mutations:3 total_elements:0",
                "role_features": "is_composite:0 reachable_nodes:0 same_type_as_primary:0 addr_in_primary_subgraph:0 ptr_reassigned_steps:0 in_array_bounds:1 int_value_changes:3 monotonic_with_partner:0 step_persistence:90 mutation_ratio:30",
            },
            {
                "id": 4,  # constant size n / target
                "features": "kind:PRIMITIVE self_ref_fields:0 ptr_out_deg:0 ptr_in_deg:0 has_cycle:0 mut_pattern:NONE rec_depth:0 array_dim:0 field_count:0 total_mutations:1 total_elements:0",
                "role_features": "is_composite:0 reachable_nodes:0 same_type_as_primary:0 addr_in_primary_subgraph:0 ptr_reassigned_steps:0 in_array_bounds:0 int_value_changes:0 monotonic_with_partner:0 step_persistence:100 mutation_ratio:0",
            },
        ],
        0,
        ["PRIMARY_ROOT", "WINDOW_BOUND", "WINDOW_BOUND", "INDEX_CURSOR", "SCRATCH_OR_ACCUM"],
    ),
]


def print_metrics(y_true: np.ndarray, y_pred: np.ndarray, labels):
    acc = float(np.mean(y_true == y_pred)) * 100.0
    macro_f1 = compute_macro_f1(y_true, y_pred, len(labels)) * 100.0
    print(f"Held-out Test ({len(y_true)} unique samples): Accuracy = {acc:.2f}%, Macro-F1 = {macro_f1:.2f}%\n")
    print("Per-class metrics:")
    for c, name in enumerate(labels):
        tp = int(np.sum((y_true == c) & (y_pred == c)))
        fp = int(np.sum((y_true != c) & (y_pred == c)))
        fn = int(np.sum((y_true == c) & (y_pred != c)))
        prec = tp / (tp + fp) * 100.0 if (tp + fp) > 0 else 0.0
        rec = tp / (tp + fn) * 100.0 if (tp + fn) > 0 else 0.0
        f1 = (2 * tp / (2 * tp + fp + fn) * 100.0) if (2 * tp + fp + fn) > 0 else 0.0
        support = int(np.sum(y_true == c))
        print(f"  {name:18s} | Support: {support:3d} | P: {prec:6.2f}% | R: {rec:6.2f}% | F1: {f1:6.2f}%")


def main():
    parser = argparse.ArgumentParser(description="Evaluate TopologyMLP and RoleMLP")
    parser.add_argument("--task", choices=["topology", "role", "both"], default="both")
    parser.add_argument("--data", default="model/data/dataset_aug.jsonl")
    parser.add_argument("--role-data", default="model/data/role_dataset.jsonl")
    parser.add_argument("--model-dir", default="model/fine_tuned")
    parser.add_argument("--seed", type=int, default=42)
    args = parser.parse_args()

    engine = CrixInferenceEngine(args.model_dir)
    failed = False

    if args.task in ("topology", "both"):
        print("=== TopologyMLP Evaluation ===")
        rows = load_deduplicated_dataset(args.data)
        _, _, test_rows = stratified_split(rows, label_idx_pos=1, seed=args.seed)
        y_true = np.array([r[1] for r in test_rows], dtype=np.int64)
        y_pred = np.array([LABEL_TO_IDX[engine.predict_topology(r[0])[0]] for r in test_rows], dtype=np.int64)
        print_metrics(y_true, y_pred, VALID_LABELS)

        print("\nTopology Edge-case probe suite:")
        probe_passed = 0
        for probe_name, feat, expected in EDGE_CASE_PROBES:
            pred, conf, _ = engine.predict_topology(feat)
            ok = pred == expected
            if ok:
                probe_passed += 1
            else:
                failed = True
            status = "PASS" if ok else "FAIL"
            print(f"  [{status}] {probe_name:26s} -> {pred:16s} (conf={conf:.3f}, expected={expected})")
        print(f"Topology probes passed: {probe_passed}/{len(EDGE_CASE_PROBES)}\n")

    if args.task in ("role", "both"):
        if engine.role_mlp is None:
            print("Error: RoleMLP weights not loaded!", file=sys.stderr)
            sys.exit(1)
        print("=== RoleMLP Evaluation ===")
        r_rows = load_deduplicated_role_dataset(args.role_data)
        _, _, r_test = stratified_split(r_rows, label_idx_pos=2, seed=args.seed)
        y_true = np.array([r[2] for r in r_test], dtype=np.int64)
        preds = []
        for topo_inp, role_inp, _ in r_test:
            _, _, probs = engine.predict_topology(topo_inp)
            rvec = encode_role_features(topo_inp, role_inp, probs)
            rlbl, _, _ = engine.role_mlp.predict_probs(rvec)
            preds.append(ROLE_TO_IDX[rlbl])
        print_metrics(y_true, np.array(preds, dtype=np.int64), VALID_ROLES)

        print("\nMulti-variable step tracking probes:")
        step_passed = 0
        for name, vars_list, exp_primary, exp_roles in STEP_TRACKING_PROBES:
            res = engine.analyze_step(vars_list)
            got_roles = [v["role"] for v in res["variables"]]
            ok = res["primary_id"] == exp_primary and got_roles == exp_roles
            if ok:
                step_passed += 1
            else:
                failed = True
            status = "PASS" if ok else "FAIL"
            print(f"  [{status}] {name:30s} -> primary_id={res['primary_id']}, roles={got_roles}")
        print(f"Step tracking probes passed: {step_passed}/{len(STEP_TRACKING_PROBES)}")

    if failed:
        sys.exit(1)


if __name__ == "__main__":
    main()
