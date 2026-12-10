#!/usr/bin/env python3
"""
features.py

Shared name-free feature parsers and vectorizers for CRIX topology classification
(TopologyMLP) and variable role classification (RoleMLP).
"""

from typing import Dict, List
import numpy as np

VALID_LABELS: List[str] = [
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

LABEL_TO_IDX: Dict[str, int] = {lbl: idx for idx, lbl in enumerate(VALID_LABELS)}

VALID_ROLES: List[str] = [
    "PRIMARY_ROOT",
    "TRAVERSAL_CURSOR",
    "INDEX_CURSOR",
    "WINDOW_BOUND",
    "SCRATCH_OR_ACCUM",
]

ROLE_TO_IDX: Dict[str, int] = {role: idx for idx, role in enumerate(VALID_ROLES)}

KIND_VOCAB = ("PRIMITIVE", "ARRAY", "STRUCT", "POINTER", "OTHER")
MUT_PATTERN_VOCAB = ("NONE", "LIFO", "FIFO", "CONVERGING", "STRIDED_2D", "RANDOM")
NUMERIC_KEYS = (
    "self_ref_fields",
    "ptr_out_deg",
    "ptr_in_deg",
    "has_cycle",
    "rec_depth",
    "array_dim",
    "field_count",
    "total_mutations",
    "total_elements",
)

FEATURE_DIM = len(KIND_VOCAB) + len(MUT_PATTERN_VOCAB) + len(NUMERIC_KEYS) + 10
ROLE_EXTRA_DIM = 13
ROLE_FEATURE_DIM = FEATURE_DIM + len(VALID_LABELS) + ROLE_EXTRA_DIM


def parse_feature_string(text: str) -> Dict[str, str]:
    tokens: Dict[str, str] = {}
    for tok in text.strip().split():
        if ":" in tok:
            k, v = tok.split(":", 1)
            tokens[k.strip()] = v.strip()
    return tokens


# Canonical token order emitted by TopologyInferrer::serialize_features().
FEATURE_ORDER = ("kind",) + NUMERIC_KEYS[:4] + ("mut_pattern",) + NUMERIC_KEYS[4:]


def format_feature_string(tokens: Dict[str, str]) -> str:
    return " ".join(f"{k}:{tokens[k]}" for k in FEATURE_ORDER if k in tokens)


def _to_float(val: str) -> float:
    try:
        return max(0.0, float(val))
    except (ValueError, TypeError):
        return 0.0


def encode_features(text: str) -> np.ndarray:
    """Encodes a serialized 11-token feature string into a 30-dim float32 vector."""
    toks = parse_feature_string(text)
    vec = np.zeros(FEATURE_DIM, dtype=np.float32)

    offset = 0
    kind = toks.get("kind", "OTHER").upper()
    if kind in KIND_VOCAB:
        vec[offset + KIND_VOCAB.index(kind)] = 1.0
    else:
        vec[offset + KIND_VOCAB.index("OTHER")] = 1.0
    offset += len(KIND_VOCAB)

    mut_pattern = toks.get("mut_pattern", "NONE").upper()
    if mut_pattern in MUT_PATTERN_VOCAB:
        vec[offset + MUT_PATTERN_VOCAB.index(mut_pattern)] = 1.0
    else:
        vec[offset + MUT_PATTERN_VOCAB.index("NONE")] = 1.0
    offset += len(MUT_PATTERN_VOCAB)

    nums: Dict[str, float] = {}
    for i, key in enumerate(NUMERIC_KEYS):
        val = _to_float(toks.get(key, "0"))
        nums[key] = val
        vec[offset + i] = float(np.log1p(val))
    offset += len(NUMERIC_KEYS)

    srf = nums["self_ref_fields"]
    pout = nums["ptr_out_deg"]
    pin = nums["ptr_in_deg"]
    adim = nums["array_dim"]
    rdep = nums["rec_depth"]

    indicators = (
        1.0 if srf == 1.0 else 0.0,
        1.0 if srf == 2.0 else 0.0,
        1.0 if srf >= 3.0 else 0.0,
        1.0 if pout == 1.0 else 0.0,
        1.0 if pout == 2.0 else 0.0,
        1.0 if pout >= 3.0 else 0.0,
        1.0 if pin >= 2.0 else 0.0,
        1.0 if adim == 1.0 else 0.0,
        1.0 if adim >= 2.0 else 0.0,
        1.0 if rdep >= 1.0 else 0.0,
    )
    for i, flag in enumerate(indicators):
        vec[offset + i] = flag

    return vec


def encode_batch(texts: List[str]) -> np.ndarray:
    return np.stack([encode_features(t) for t in texts], axis=0)


def encode_role_features(
    topo_feat_str: str,
    role_feat_str: str,
    topo_probs: np.ndarray,
) -> np.ndarray:
    """Encodes topology features + topology probabilities + relational role metrics into 54 dims."""
    base = encode_features(topo_feat_str)
    rtoks = parse_feature_string(role_feat_str)

    is_comp = 1.0 if _to_float(rtoks.get("is_composite", "0")) > 0 else 0.0
    reach = _to_float(rtoks.get("reachable_nodes", "0"))
    same_t = 1.0 if _to_float(rtoks.get("same_type_as_primary", "0")) > 0 else 0.0
    in_sub = 1.0 if _to_float(rtoks.get("addr_in_primary_subgraph", "0")) > 0 else 0.0
    ptr_re = _to_float(rtoks.get("ptr_reassigned_steps", "0"))
    in_bnd = 1.0 if _to_float(rtoks.get("in_array_bounds", "0")) > 0 else 0.0
    int_chg = _to_float(rtoks.get("int_value_changes", "0"))
    mono_p = 1.0 if _to_float(rtoks.get("monotonic_with_partner", "0")) > 0 else 0.0
    persist = min(100.0, _to_float(rtoks.get("step_persistence", "0"))) / 100.0
    mut_rat = min(100.0, _to_float(rtoks.get("mutation_ratio", "0"))) / 100.0

    extra = np.array(
        [
            is_comp,
            float(np.log1p(reach)),
            same_t,
            in_sub,
            float(np.log1p(ptr_re)),
            in_bnd,
            float(np.log1p(int_chg)),
            mono_p,
            persist,
            mut_rat,
            1.0 if reach > 0 else 0.0,
            1.0 if ptr_re > 0 else 0.0,
            1.0 if int_chg > 0 else 0.0,
        ],
        dtype=np.float32,
    )
    probs = np.asarray(topo_probs, dtype=np.float32).reshape(-1)
    return np.concatenate([base, probs, extra], axis=0)
