#!/usr/bin/env python3
"""
generate_dataset.py

Generates name-free training dataset for CodeT5-small DSA topology classification.
Zero variable names, zero field names, zero type names.
Input is purely topological and behavioral metrics.
"""

import argparse
import json
import os
import re
import sys
from typing import Dict, List, Tuple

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

def determine_kind(t: str) -> str:
    t_clean = t.replace("std::", "").strip()
    if "*" in t_clean:
        return "POINTER"
    if "vector" in t_clean or "[" in t_clean or "array" in t_clean:
        return "ARRAY"
    if any(k in t_clean for k in ["struct", "class", "pair", "map", "set", "stack", "queue"]):
        return "STRUCT"
    if t_clean in ["int", "long", "long long", "float", "double", "char", "bool", "size_t", "int64_t", "uint32_t", "short"]:
        return "PRIMITIVE"
    return "OTHER"

def get_bare_type(t: str) -> str:
    s = t.lower()
    s = re.sub(r"[\*&]", "", s).strip()
    s = re.sub(r"const\s+", "", s).strip()
    m = re.search(r"([a-z0-9_]+)<(.+)>", s)
    if m:
        return m.group(1).strip()
    if ":" in s:
        s = s.split(":")[-1]
    return s.strip()

def extract_struct_fields(code: str) -> Dict[str, List[Tuple[str, str]]]:
    structs = {}
    struct_pattern = re.compile(r"struct\s+([A-Za-z0-9_]+)\s*\{([^}]+)\};", re.DOTALL)
    for m in struct_pattern.finditer(code):
        s_name = m.group(1).strip()
        body = m.group(2)
        fields = []
        for line in body.split(";"):
            line = line.strip()
            if not line:
                continue
            parts = line.split()
            if len(parts) >= 2:
                f_name = parts[-1].lstrip("*&")
                f_type = " ".join(parts[:-1])
                if f_name and f_type:
                    fields.append((f_name, f_type))
        structs[s_name.lower()] = fields
    return structs

def find_primary_topology(code: str, content: str, title: str) -> str:
    c = code.lower()
    desc = (content + " " + title).lower()

    if "binary search tree" in desc or "bst" in desc or "binary tree" in desc or "treenode" in c:
        return "BINARY_TREE"
    if "linked list" in desc or "listnode" in c or "singly linked" in desc:
        return "LINKED_LIST"
    if "recursion" in desc or "backtracking" in desc or "dfs" in desc or "permutations" in desc:
        return "RECURSION_TREE"
    if "matrix" in desc or "grid" in desc or "vector<vector<" in c:
        return "GRID_2D"
    if "stack" in desc or "stack<" in c:
        return "STACK"
    if "priority_queue" in c or "queue" in desc or "queue<" in c:
        return "QUEUE"
    if "hash" in desc or "unordered_map" in c or "unordered_set" in c or "map<" in c:
        return "HASH_MAP"
    if "graph" in desc or "connected components" in desc:
        return "GENERAL_GRAPH"
    if "tree" in desc and "children" in c:
        return "GENERAL_TREE"
    if "array" in desc or "vector<" in c or "sort" in desc or "two sum" in desc:
        return "SEQUENCE_1D"
    return "GENERIC_SCALAR"

def build_name_free_feature_string(var_type: str, primary_topo: str, struct_fields: Dict[str, List[Tuple[str, str]]]) -> str:
    kind = determine_kind(var_type)
    bare = get_bare_type(var_type)

    self_ref_fields = 0
    if bare in struct_fields:
        for _, ftype in struct_fields[bare]:
            if bare in ftype.lower() and ("*" in ftype or "&" in ftype):
                self_ref_fields += 1

    ptr_out_deg = 0
    ptr_in_deg = 0
    has_cycle = 0
    if primary_topo == "BINARY_TREE":
        ptr_out_deg = 2
        ptr_in_deg = 1
        self_ref_fields = max(self_ref_fields, 2)
    elif primary_topo == "LINKED_LIST":
        ptr_out_deg = 1
        ptr_in_deg = 1
        self_ref_fields = max(self_ref_fields, 1)
    elif primary_topo in ["GENERAL_TREE", "GENERAL_GRAPH"]:
        ptr_out_deg = 3
        ptr_in_deg = 1
        has_cycle = 1 if primary_topo == "GENERAL_GRAPH" else 0

    mut_pattern = "NONE"
    if primary_topo == "STACK":
        mut_pattern = "LIFO"
    elif primary_topo == "QUEUE":
        mut_pattern = "FIFO"
    elif primary_topo == "GRID_2D":
        mut_pattern = "STRIDED_2D"

    array_dim = 0
    if "vector<vector<" in var_type.lower() or "[][" in var_type:
        array_dim = 2
    elif "vector<" in var_type.lower() or "[" in var_type:
        array_dim = 1

    field_count = len(struct_fields.get(bare, []))
    rec_depth = 2 if primary_topo == "RECURSION_TREE" else 0

    features = (
        f"kind:{kind} "
        f"self_ref_fields:{self_ref_fields} "
        f"ptr_out_deg:{ptr_out_deg} "
        f"ptr_in_deg:{ptr_in_deg} "
        f"has_cycle:{has_cycle} "
        f"mut_pattern:{mut_pattern} "
        f"rec_depth:{rec_depth} "
        f"array_dim:{array_dim} "
        f"field_count:{field_count} "
        f"total_mutations:{4 if mut_pattern != 'NONE' else 1} "
        f"total_elements:{10 if array_dim > 0 else 1}"
    )
    return features

def generate_from_leetcode(max_examples: int = 2000) -> List[Dict[str, str]]:
    from datasets import load_dataset
    print("Loading LeetCode problems for name-free dataset generation...")
    ds = load_dataset("greengerong/leetcode", split="train")
    samples = []

    for item in ds:
        code = item.get("c++", "")
        content = item.get("content", "")
        title = item.get("title", "")
        if not code or len(code.strip()) < 20:
            continue

        primary_topo = find_primary_topology(code, content, title)
        struct_fields = extract_struct_fields(code)
        if "listnode" not in struct_fields and "listnode" in code.lower():
            struct_fields["listnode"] = [("v", "int"), ("p", "ListNode*")]
        if "treenode" not in struct_fields and "treenode" in code.lower():
            struct_fields["treenode"] = [("v", "int"), ("p1", "TreeNode*"), ("p2", "TreeNode*")]

        # Produce primary target sample
        if primary_topo == "BINARY_TREE":
            feat = build_name_free_feature_string("TreeNode*", "BINARY_TREE", struct_fields)
            samples.append({"input": feat, "label": "BINARY_TREE"})
        elif primary_topo == "LINKED_LIST":
            feat = build_name_free_feature_string("ListNode*", "LINKED_LIST", struct_fields)
            samples.append({"input": feat, "label": "LINKED_LIST"})
        elif primary_topo == "GRID_2D":
            feat = build_name_free_feature_string("vector<vector<int>>", "GRID_2D", struct_fields)
            samples.append({"input": feat, "label": "GRID_2D"})
        elif primary_topo == "STACK":
            feat = build_name_free_feature_string("stack<int>", "STACK", struct_fields)
            samples.append({"input": feat, "label": "STACK"})
        elif primary_topo == "QUEUE":
            feat = build_name_free_feature_string("queue<int>", "QUEUE", struct_fields)
            samples.append({"input": feat, "label": "QUEUE"})
        elif primary_topo == "HASH_MAP":
            feat = build_name_free_feature_string("unordered_map<int,int>", "HASH_MAP", struct_fields)
            samples.append({"input": feat, "label": "HASH_MAP"})
        elif primary_topo == "RECURSION_TREE":
            feat = build_name_free_feature_string("int", "RECURSION_TREE", struct_fields)
            samples.append({"input": feat, "label": "RECURSION_TREE"})
        elif primary_topo == "SEQUENCE_1D":
            feat = build_name_free_feature_string("vector<int>", "SEQUENCE_1D", struct_fields)
            samples.append({"input": feat, "label": "SEQUENCE_1D"})

        # Also add scalar primitives
        feat_scalar = build_name_free_feature_string("int", "GENERIC_SCALAR", struct_fields)
        samples.append({"input": feat_scalar, "label": "GENERIC_SCALAR"})

        if len(samples) >= max_examples:
            break

    return samples

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", default="model/data/dataset.jsonl")
    parser.add_argument("--max-samples", type=int, default=2000)
    args = parser.parse_args()

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    samples = generate_from_leetcode(max_examples=args.max_samples)

    dist = {}
    for s in samples:
        dist[s["label"]] = dist.get(s["label"], 0) + 1

    print("Name-free dataset distribution:")
    for k, v in sorted(dist.items(), key=lambda x: -x[1]):
        print(f"  {k:15}: {v:5} ({v / len(samples) * 100:.1f}%)")

    with open(args.out, "w", encoding="utf-8") as f:
        for s in samples:
            f.write(json.dumps(s) + "\n")

    print(f"Saved {len(samples)} pure name-free samples to {args.out}")

if __name__ == "__main__":
    main()
