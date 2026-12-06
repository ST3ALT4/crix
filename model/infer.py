#!/usr/bin/env python3
"""
infer.py

Long-lived model sidecar for CRIX topology and variable-role inference.
Loads lightweight NumPy weights for TopologyMLP and RoleMLP (<100ms startup, CPU only).

Supports two JSON request formats on stdin:
1. Single variable topology classification:
   {"input": "kind:POINTER self_ref_fields:2 ..."}
   -> {"label": "BINARY_TREE", "confidence": 1.0}

2. Step-level batch topology + role classification (zero-name variable tracking):
   {"action": "analyze_step", "variables": [{"id": 0, "features": "...", "role_features": "..."}]}
   -> {"primary_id": 0, "variables": [{"id": 0, "topology": "...", "role": "...", ...}]}
"""

import json
import os
import sys
from typing import Any, Dict, List, Tuple
import numpy as np

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

from features import (  # noqa: E402
    VALID_LABELS,
    VALID_ROLES,
    encode_features,
    encode_role_features,
    parse_feature_string,
)

# Structural richness ranking (used purely on model-predicted DSATopology + reachable_nodes, zero variable names)
TOPOLOGY_PRIORITY: Dict[str, int] = {
    "BINARY_TREE": 95,
    "GENERAL_TREE": 95,
    "GENERAL_GRAPH": 95,
    "LINKED_LIST": 90,
    "GRID_2D": 85,
    "STACK": 80,
    "QUEUE": 80,
    "SEQUENCE_1D": 78,
    "HASH_MAP": 72,
    "RECURSION_TREE": 50,
    "GENERIC_SCALAR": 10,
}


class NumpyMLP:
    def __init__(self, model_dir: str, cfg_name: str, npz_name: str, default_labels: List[str]):
        cfg_path = os.path.join(model_dir, cfg_name)
        npz_path = os.path.join(model_dir, npz_name)
        if not os.path.exists(cfg_path) or not os.path.exists(npz_path):
            raise FileNotFoundError(f"Missing {cfg_name} or {npz_name} in {model_dir}")

        with open(cfg_path, "r", encoding="utf-8") as f:
            cfg = json.load(f)

        self.labels = cfg.get("labels", default_labels)
        self.mean = np.array(cfg["mean"], dtype=np.float32)
        self.std = np.array(cfg["std"], dtype=np.float32)

        data = np.load(npz_path)
        self.layers = []
        idx = 0
        while f"W{idx}" in data and f"b{idx}" in data:
            self.layers.append((data[f"W{idx}"], data[f"b{idx}"]))
            idx += 1
        if not self.layers:
            raise ValueError(f"No linear layer weights found in {npz_path}")

    def predict_probs(self, raw_vec: np.ndarray) -> Tuple[str, float, np.ndarray]:
        h = (raw_vec - self.mean) / self.std
        for i, (W, b) in enumerate(self.layers):
            h = W @ h + b
            if i + 1 < len(self.layers):
                h = np.maximum(h, 0.0)
        logits = h - np.max(h)
        probs = np.exp(logits)
        probs = probs / np.sum(probs)
        best_idx = int(np.argmax(probs))
        return self.labels[best_idx], float(probs[best_idx]), probs


class CrixInferenceEngine:
    def __init__(self, model_dir: str):
        self.topo_mlp = NumpyMLP(model_dir, "config.json", "weights.npz", VALID_LABELS)
        role_cfg = os.path.join(model_dir, "role_config.json")
        role_npz = os.path.join(model_dir, "role_weights.npz")
        self.role_mlp = (
            NumpyMLP(model_dir, "role_config.json", "role_weights.npz", VALID_ROLES)
            if os.path.exists(role_cfg) and os.path.exists(role_npz)
            else None
        )

    def predict_topology(self, inp_text: str) -> Tuple[str, float, np.ndarray]:
        return self.topo_mlp.predict_probs(encode_features(inp_text))

    def analyze_step(self, variables: List[Dict[str, Any]]) -> Dict[str, Any]:
        if not variables:
            return {"primary_id": -1, "variables": []}

        results = []
        best_score = -1e9
        primary_id = variables[0].get("id", 0)

        for item in variables:
            vid = item.get("id", 0)
            topo_str = item.get("features", "")
            role_str = item.get("role_features", "")

            topo_lbl, topo_conf, topo_probs = self.predict_topology(topo_str)

            if self.role_mlp is not None and role_str:
                role_vec = encode_role_features(topo_str, role_str, topo_probs)
                role_lbl, role_conf, _ = self.role_mlp.predict_probs(role_vec)
            else:
                role_lbl = "PRIMARY_ROOT" if topo_lbl != "GENERIC_SCALAR" else "SCRATCH_OR_ACCUM"
                role_conf = topo_conf

            rtoks = parse_feature_string(role_str)
            try:
                reach = int(float(rtoks.get("reachable_nodes", "0")))
            except ValueError:
                reach = 0
            try:
                ptr_reassigned = int(float(rtoks.get("ptr_reassigned_steps", "0")))
            except ValueError:
                ptr_reassigned = 0
            try:
                mut_ratio = int(float(rtoks.get("mutation_ratio", "0")))
            except ValueError:
                mut_ratio = 0

            # Rank primary candidate purely by predicted role, predicted topology richness,
            # reachable nodes/elements, and stability (zero variable names).
            role_bonus = 200.0 if role_lbl == "PRIMARY_ROOT" else (40.0 if role_lbl == "TRAVERSAL_CURSOR" else 0.0)
            topo_score = float(TOPOLOGY_PRIORITY.get(topo_lbl, 10))
            reach_bonus = min(64.0, float(reach)) * 3.0
            stability_bonus = 10.0 if ptr_reassigned == 0 else 0.0
            mut_bonus = min(5.0, float(mut_ratio) * 0.05)
            score = role_bonus + topo_score + reach_bonus + stability_bonus + mut_bonus + topo_conf

            if score > best_score:
                best_score = score
                primary_id = vid

            results.append(
                {
                    "id": vid,
                    "topology": topo_lbl,
                    "role": role_lbl,
                    "topo_conf": round(topo_conf, 4),
                    "role_conf": round(role_conf, 4),
                }
            )

        return {"primary_id": primary_id, "variables": results}


def main():
    default_dir = os.path.join(SCRIPT_DIR, "fine_tuned")
    model_dir = sys.argv[1] if len(sys.argv) > 1 else default_dir
    verbose = os.environ.get("CRIX_VERBOSE", "0") == "1"

    if verbose:
        sys.stderr.write(f"[infer.py] Loading models from {model_dir}...\n")
        sys.stderr.flush()

    try:
        engine = CrixInferenceEngine(model_dir)
        if verbose:
            sys.stderr.write("[infer.py] Models ready. Waiting for input...\n")
            sys.stderr.flush()
    except Exception as e:
        sys.stderr.write(f"[infer.py] Fatal error loading models: {e}\n")
        sys.stderr.flush()
        sys.exit(1)

    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            req = json.loads(line)
            if req.get("action") == "analyze_step":
                resp = engine.analyze_step(req.get("variables", []))
                print(json.dumps(resp), flush=True)
                continue

            inp_text = req.get("input", "")
            if not inp_text:
                print(json.dumps({"error": "empty input"}), flush=True)
                continue

            pred_label, confidence, _ = engine.predict_topology(inp_text)
            if pred_label not in VALID_LABELS:
                err_msg = f"unrecognised label: '{pred_label}'"
                sys.stderr.write(f"[infer.py] Error: {err_msg}\n")
                sys.stderr.flush()
                print(json.dumps({"error": err_msg}), flush=True)
                continue

            print(json.dumps({"label": pred_label, "confidence": round(confidence, 4)}), flush=True)
        except Exception as e:
            err_msg = str(e)
            sys.stderr.write(f"[infer.py] Inference error: {err_msg}\n")
            sys.stderr.flush()
            print(json.dumps({"error": err_msg}), flush=True)


if __name__ == "__main__":
    main()
