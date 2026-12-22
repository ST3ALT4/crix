#!/usr/bin/env python3
"""
labels.py

The label schema (rendering decisions, see LABELING.md), shared by
autolabel.py, real_eval.py and the model code.

A label file:
  "source"   path of the program
  "vars"     {key: {"layout", "display", "target"?, "source"?, "uncertain"?}}
  "primary"  {fn: [vars]}
Keys are "var" or "fn::var".
"""

from typing import Dict, List, Optional

LAYOUTS = ["SCALAR", "ARRAY", "GRID", "LINKED_LIST", "BINARY_TREE", "NARY_TREE", "GRAPH", "STACK", "QUEUE",
           "HEAP", "MAP_SET"]
DISPLAYS = ["STRUCTURE", "NODE_MARKER", "INDEX_MARKER", "RANGE_BOUND", "WATCH", "HIDE"]
MARKERS = ("NODE_MARKER", "INDEX_MARKER", "RANGE_BOUND")     # displays that need a target


def validate(lab: dict) -> List[str]:
    """Schema problems in a label file (empty list = valid)."""
    errs = []
    for k, v in lab.get("vars", {}).items():
        if v.get("layout") not in LAYOUTS:
            errs.append(f"{k}: bad layout {v.get('layout')}")
        if v.get("display") not in DISPLAYS:
            errs.append(f"{k}: bad display {v.get('display')}")
        if v.get("layout") == "SCALAR" and v.get("display") in ("STRUCTURE", "NODE_MARKER"):
            errs.append(f"{k}: SCALAR cannot be {v['display']}")
        if "target" in v and v["display"] not in MARKERS:
            errs.append(f"{k}: target on a {v['display']}")
    for fn, names in lab.get("primary", {}).items():
        if not isinstance(names, list) or not names:
            errs.append(f"primary {fn}: empty")
    return errs


def lookup(vars_: Dict[str, dict], fn: str, name: str) -> Optional[dict]:
    return vars_.get(f"{fn}::{name}") or vars_.get(name)
