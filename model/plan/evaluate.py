#!/usr/bin/env python3
"""Score a trained plan model the way CRIX draws: one decision per function and variable.

  python3 evaluate.py runs/plan/best.pt                  # test sets: reviewed (hand-checked LeetCode test
                                                         # programs), real_labels, the whole LeetCode test split
  python3 evaluate.py runs/plan/best.pt --baseline runs/v2_predictions.json

decode() mirrors decode_functions() in src/model/plan_model.cpp (test_parity.py
checks that). Every (program, function, own variable) counts once, however long
the function's loops run.
"""
import argparse
import collections
import json
import os
from typing import Dict, List, Optional

import torch

from features import DISPLAYS, IGNORE, LAYOUTS, MARKERS, base_name, batches, build, collate
from model import load

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, "..", "data")
TEST_SETS = {"reviewed": (os.path.join(DATA, "leetcode/data/arena/test"), os.path.join(DATA, "reviewed_labels")),
             "real_labels": (os.path.join(DATA, "leetcode/data/real"), os.path.join(DATA, "real_labels")),
             "leetcode_test": (os.path.join(DATA, "leetcode/data/arena/test"),)}
SCALAR = LAYOUTS.index("SCALAR")
STRUCTURE, NODE_MARKER = DISPLAYS.index("STRUCTURE"), DISPLAYS.index("NODE_MARKER")


def decode(functions: List[dict], layout, display, target, primary) -> List[dict]:
    """One program's functions and their logits -> [{"vars": [(layout, display, target index or None)], "primary"}]."""
    out, decided = [], {}
    display = display.clone()
    lay = layout.argmax(-1)
    display[lay == SCALAR] = display[lay == SCALAR].index_fill(-1, torch.tensor([STRUCTURE, NODE_MARKER]), -1e9)
    dis = display.argmax(-1)
    for k, f in enumerate(functions):
        rows = [[int(lay[k, i]), int(dis[k, i])] for i in range(f["V"])]
        for i, r in enumerate(rows):
            if f["own"][i]:
                decided[(f["function"], f["names"][i])] = r
        out.append(rows)
    plans = []
    for k, f in enumerate(functions):
        V = f["V"]
        rows = [r if f["own"][i] else decided.get((f["decl"][i], f["names"][i]), r) for i, r in enumerate(out[k])]
        structs = [i for i, r in enumerate(rows) if r[1] == STRUCTURE]
        vars_ = []
        for i, (l, d) in enumerate(rows):
            t = None
            if DISPLAYS[d] in MARKERS:
                best = float(target[k, i, -1])
                for j in structs:
                    if j != i and float(target[k, i, j]) > best:
                        best, t = float(target[k, i, j]), j
            vars_.append((l, d, t))
        plans.append({"vars": vars_, "primary": max(structs, key=lambda i: float(primary[k, i])) if structs else None})
        assert V == len(vars_)
    return plans


@torch.no_grad()
def predict(model, data: List[dict], device: str, size: int = 8) -> Dict[str, List[dict]]:
    """{program: decoded plans, one per function}."""
    model.eval()
    out = {}
    for progs in batches(data, size, shuffle=False):
        b = collate(progs, device)
        with torch.autocast(device, dtype=torch.bfloat16, enabled=device == "cuda"):
            logits = model(b)
        logits = [x.float().cpu() for x in logits]
        at = 0
        for p in progs:
            n = len(p["functions"])
            out[p["name"]] = decode(p["functions"], *(x[at:at + n] for x in logits))
            at += n
    return out


# Layouts with too few LeetCode programs to choose a model by; they are trained on and reported.
LATER = ("GRAPH", "HEAP", "NARY_TREE")


def macro_f1(pairs, classes) -> tuple:
    per = {}
    for c, name in enumerate(classes):
        tp = sum(g == c and p == c for g, p in pairs)
        fp = sum(g != c and p == c for g, p in pairs)
        fn = sum(g == c and p != c for g, p in pairs)
        if tp + fn:
            per[name] = (2 * tp / (2 * tp + fp + fn), tp + fn)
    return sum(f for f, _ in per.values()) / max(1, len(per)), per


def score(data: List[dict], plans: Dict[str, List[dict]], only: Optional[set] = None, certain: bool = False) -> dict:
    """Macro-F1 of layout and display, accuracy of marker targets and of each function's main structure.
    only: the (program, function, variable) keys to count. certain: skip labels the labeller marked uncertain."""
    lay, dis, tgt, prim = [], [], collections.defaultdict(list), []
    for p in data:
        for f, pl in zip(p["functions"], plans[p["name"]]):
            g, counted = f["gold"], False
            for i in range(f["V"]):
                if not f["own"][i] or g["layout"][i] == IGNORE:
                    continue
                if only is not None and (p["name"], f["function"], base_name(f["names"][i])) not in only:
                    continue
                if certain and "uncertain" in g and g["uncertain"][i]:
                    continue
                counted = True
                l, d, t = pl["vars"][i]
                lay.append((int(g["layout"][i]), l))
                dis.append((int(g["display"][i]), d))
                if 0 <= int(g["target"][i]) < f["V"]:
                    tgt[DISPLAYS[int(g["display"][i])]].append(t == int(g["target"][i]))
            if counted and bool(g["primary"].any()):
                prim.append(pl["primary"] is not None and bool(g["primary"][pl["primary"]]))
    mean = lambda x: sum(x) / max(1, len(x))  # noqa: E731
    lf, lper = macro_f1(lay, LAYOUTS)
    df, dper = macro_f1(dis, DISPLAYS)
    flat = [x for v in tgt.values() for x in v]
    basic = mean([f for c, (f, _) in lper.items() if c not in LATER])
    return {"layout": lf, "layout_basic": basic, "display": df, "target": mean(flat), "primary": mean(prim),
            "layout_per": lper, "display_per": dper, "target_per": {k: (mean(v), len(v)) for k, v in tgt.items()},
            "n": (len(lay), len(flat), len(prim))}


def overall(s: dict) -> float:
    """The number models are selected by (layout: the basic structures only)."""
    return (s["layout_basic"] + s["display"] + s["target"] + s["primary"]) / 4


def baseline_plans(data: List[dict], pred: dict) -> tuple:
    """Saved v2 predictions as plans, and the keys they cover."""
    plans, keys = {}, set()
    for p in data:
        q = pred.get(p["name"], {"vars": {}, "primary": {}})
        plans[p["name"]] = []
        for f in p["functions"]:
            names = [base_name(n) for n in f["names"]]
            got, rows = q["vars"].get(f["function"], {}), []
            for n in names:
                l, d, t = got.get(n, ("SCALAR", "HIDE", None))
                rows.append((LAYOUTS.index(l), DISPLAYS.index(d), names.index(t) if t in names else None))
                if n in got:
                    keys.add((p["name"], f["function"], n))
            main = q["primary"].get(f["function"])
            plans[p["name"]].append({"vars": rows, "primary": names.index(main) if main in names else None})
    return plans, keys


def report(name: str, s: dict, detail: bool = True) -> None:
    print(f"{name}: layout F1 {s['layout_basic']:.3f} (all classes {s['layout']:.3f})  display F1 {s['display']:.3f}  target {s['target']:.3f}  "
          f"primary {s['primary']:.3f}   [{s['n'][0]} variables, {s['n'][1]} targets, {s['n'][2]} functions]")
    if detail:
        for k in ("layout_per", "display_per", "target_per"):
            print(f"  {k[:-4]}: " + ", ".join(f"{c} {f:.2f} (n={n})" for c, (f, n) in s[k].items()))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("checkpoint")
    ap.add_argument("--sets", nargs="+", default=list(TEST_SETS), help="names above, or dirs with labels/ + features/")
    ap.add_argument("--baseline", default="", help="saved predictions to score on the variables they cover")
    args = ap.parse_args()
    device = "cuda" if torch.cuda.is_available() else "cpu"
    model = load(args.checkpoint, device)
    base = {}
    if args.baseline:
        with open(args.baseline) as f:
            base = json.load(f)
    for name in args.sets:
        where = TEST_SETS.get(name, (name,))
        if not os.path.isdir(where[-1] if len(where) > 1 else os.path.join(where[0], "labels")):
            print(f"{name}: no labels yet, skipped")
            continue
        data = build(*where)
        if not data:
            print(f"{name}: no labels yet, skipped")
            continue
        plans = predict(model, data, device)
        report(name, score(data, plans))
        for lang in (".c", ".cpp", ".rs", ".go", ".py"):
            sub = [p for p in data if p["name"].endswith(lang)]
            if sub:
                report(f"  {lang[1:]:3s}", score(sub, plans), False)
        if name in base:
            bp, keys = baseline_plans(data, base[name])
            print("  on the variables the baseline saw too:")
            report("    baseline", score(data, bp, keys), False)
            report("    model   ", score(data, plans, keys), False)


if __name__ == "__main__":
    main()
