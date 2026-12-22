"""Loading of `crix-features --plan-inputs` dumps and their labels, as tensors.

The numbers are computed in C++ (src/model/plan_features.cpp); this file only
mirrors the sizes of include/model/plan_features.h. One program holds its
program input and one record per function that ran (its variables, then its
callers'), because the model decides once per function.
"""
import json
import os
import random
import sys
from collections import deque
from concurrent.futures import ProcessPoolExecutor, ThreadPoolExecutor
from typing import List, Optional

import torch

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))
sys.path.insert(0, os.path.join(HERE, "..", "data"))
from labels import DISPLAYS, LAYOUTS, MARKERS, lookup  # noqa: E402
from real_eval import base_name, short_function  # noqa: E402

VERSION = 2
LEX_VOCAB = 4096
MAX_TOKENS = 2048
MAX_NODES = 256
HOVER_LEN = 16
TOKEN_ROLES = 21
MAX_VARS = 64
MAX_SNAPSHOTS = 64
RUN_SNAPSHOTS = 16
TYPE_LEN = 8
NUM_FLAGS = 19
NUM_RELATIONS = 9
CAT_SIZES = [5, 2, 4, 7, 6, 6, 4, 2, 5, 2, 2, 4, 3, 7, 4, 3, 3, 3, 5]
NUM_CAT = len(CAT_SIZES)

LAYOUT_ID = {k: i for i, k in enumerate(LAYOUTS)}
DISPLAY_ID = {k: i for i, k in enumerate(DISPLAYS)}
IGNORE = -100


def read_dump(path: str):
    """(plan_program, [plan_function]) of one dump."""
    prog, fns = None, []
    with open(path) as f:
        for line in f:
            if line.startswith('{"plan_program"'):
                prog = json.loads(line)["plan_program"]
                if prog.get("version") != VERSION:
                    raise ValueError(f"{path}: plan inputs version {prog.get('version')} != {VERSION}")
            elif line.startswith('{"plan_function"'):
                fns.append(json.loads(line)["plan_function"])
    return prog, fns


def function_gold(fn: dict, lab: dict) -> dict:
    """Per-variable training targets (IGNORE where the label does not say)."""
    V, name = fn["V"], short_function(fn["function"])
    names = [base_name(n) for n in fn["names"]]
    primary = set(lab.get("primary", {}).get(name, []))
    gold = {"layout": [], "display": [], "target": [], "primary": [int(n in primary) for n in names],
            "uncertain": []}
    for n in names:
        g = lookup(lab.get("vars", {}), name, n)
        gold["uncertain"].append(int(bool(g and g.get("uncertain"))))
        gold["layout"].append(LAYOUT_ID[g["layout"]] if g else IGNORE)
        gold["display"].append(DISPLAY_ID[g["display"]] if g else IGNORE)
        if not g or g["display"] not in MARKERS or not g.get("target"):
            gold["target"].append(IGNORE)          # no marker, or nobody knows what it marks
        else:                                      # V = "none": its structure is not visible here
            gold["target"].append(names.index(g["target"]) if g["target"] in names else V)
    return gold


def program_tensors(prog: dict) -> dict:
    t = lambda x: torch.tensor(x, dtype=torch.int16)  # noqa: E731
    return {"T": prog["T"], "N": prog["N"], "tok_lex": t(prog["tok_lex"]), "tok_sym": t(prog["tok_sym"]),
            "tok_role": t(prog["tok_role"]), "node_kind": t(prog["node_kind"]), "node_param": t(prog["node_param"]),
            "node_hover": t(prog["node_hover"]).view(prog["N"], HOVER_LEN)}


def function_tensors(f: dict) -> dict:
    V, S = f["V"], f["S"]
    return {"function": short_function(f["function"]), "names": f["names"],
            "decl": [short_function(d) for d in f["decl"]], "V": V, "S": S,
            "node": torch.tensor(f["node"], dtype=torch.int16), "own": torch.tensor(f["own"], dtype=torch.int8),
            "flags": torch.tensor(f["flags"], dtype=torch.int32),
            "type": torch.tensor(f["type"], dtype=torch.int16).view(V, TYPE_LEN),
            "cat": torch.tensor(f["cat"], dtype=torch.int8).view(S, V, NUM_CAT),
            "seen": torch.tensor(f["seen"], dtype=torch.int8).view(S, V),
            "rels": torch.tensor(f["rels"], dtype=torch.float32).view(-1, 4)}


def program_example(path: str, lab: Optional[dict] = None) -> Optional[dict]:
    prog, fns = read_dump(path)
    fns = [f for f in fns if f["V"] > 0 and f["S"] > 0]
    if prog is None or not fns:
        return None
    out = {"program": program_tensors(prog), "functions": [function_tensors(f) for f in fns]}
    if lab is not None:
        for t, f in zip(out["functions"], fns):
            t["gold"] = {k: torch.tensor(v, dtype=torch.int16) for k, v in function_gold(f, lab).items()}
    return out


def _load(job):
    name, path, lab = job
    ex = program_example(path, lab)
    if ex is None:
        return None
    ex["name"] = name
    ex["problem"] = str(lab.get("problem", name))   # every answer to one problem stays on one side of the split
    return ex


def build(data_dir: str, label_dir: str = "") -> List[dict]:
    """Every labelled program of DATA_DIR (labels/ + features/), cached in its plan_cache.pt."""
    label_dir, dump_dir = label_dir or os.path.join(data_dir, "labels"), os.path.join(data_dir, "features")
    names = sorted(n[:-5] for n in os.listdir(label_dir) if n.endswith(".json") and n != "programs.json")
    names = [n for n in names if os.path.exists(os.path.join(dump_dir, n + ".jsonl"))]
    stamp = [VERSION, len(names), max([os.path.getmtime(p) for p in (
        __file__, *(os.path.join(label_dir, n + ".json") for n in names),
        *(os.path.join(dump_dir, n + ".jsonl") for n in names))])]
    cache = os.path.join(data_dir, f"plan_cache_{os.path.basename(os.path.normpath(label_dir))}.pt")
    if os.path.exists(cache):
        c = torch.load(cache, weights_only=False)
        if c["stamp"] == stamp:
            return c["data"]
    jobs = []
    for n in names:
        with open(os.path.join(label_dir, n + ".json")) as f:
            jobs.append((n, os.path.join(dump_dir, n + ".jsonl"), json.load(f)))
    torch.multiprocessing.set_sharing_strategy("file_system")
    with ProcessPoolExecutor(8) as ex:
        data = [x for x in ex.map(_load, jobs, chunksize=32) if x]
    torch.save({"stamp": stamp, "data": data}, cache)
    return data


def split(data: List[dict], frac: float = 0.1):
    """(train, validation): 10% of the problems, whatever the run's seed. Some problems share an answer
    word for word; validation leaves out the programs that training also holds."""
    probs = sorted({d["problem"] for d in data})
    random.Random(0).shuffle(probs)
    held = set(probs[:int(len(probs) * frac)])
    text = lambda d: d["program"]["tok_lex"].numpy().tobytes() + d["program"]["tok_sym"].numpy().tobytes()  # noqa: E731
    fit = [d for d in data if d["problem"] not in held]
    seen = {text(d) for d in fit}
    return fit, [d for d in data if d["problem"] in held and text(d) not in seen]


def run_snapshots(S: int) -> List[int]:
    """The snapshots CRIX reads (plan::run_snapshots)."""
    n = min(S, RUN_SNAPSHOTS)
    return [i * (S - 1) // (n - 1) for i in range(n)] if n > 1 else [0]


def collate(programs: List[dict], device, train: bool = False, max_functions: int = 0) -> dict:
    """Programs padded to [P, T] / [P, N], their functions to [F, S, V]; `prog_of` maps function -> program.
    Training shuffles symbol slots and samples functions and snapshots; otherwise exactly what C++ feeds."""
    P = len(programs)
    T = max(1, max(p["program"]["T"] for p in programs))
    N = max(1, max(p["program"]["N"] for p in programs))
    z = lambda *s: torch.zeros(*s, dtype=torch.long)  # noqa: E731
    b = {"tok_lex": z(P, T), "tok_sym": z(P, T) - 1, "tok_role": z(P, T), "tok_mask": torch.zeros(P, T),
         "node_kind": z(P, N), "node_param": z(P, N), "node_hover": z(P, N, HOVER_LEN), "node_mask": torch.zeros(P, N)}
    b["slot_perm"] = torch.stack([torch.randperm(MAX_NODES) if train else torch.arange(MAX_NODES) for _ in range(P)])
    fns, prog_of = [], []
    for i, p in enumerate(programs):
        g = p["program"]
        for k in ("tok_lex", "tok_sym", "tok_role"):
            b[k][i, :g["T"]] = g[k]
        b["tok_mask"][i, :g["T"]] = 1
        for k in ("node_kind", "node_param", "node_hover"):
            b[k][i, :g["N"]] = g[k]
        b["node_mask"][i, :g["N"]] = 1
        chosen = p["functions"]
        if max_functions and len(chosen) > max_functions:
            chosen = random.sample(chosen, max_functions)
        fns += chosen
        prog_of += [i] * len(chosen)
    F, V = len(fns), max(f["V"] for f in fns)
    snaps = [sorted(random.sample(range(f["S"]), RUN_SNAPSHOTS)) if train and f["S"] > RUN_SNAPSHOTS
             else run_snapshots(f["S"]) for f in fns]
    S = max(map(len, snaps))
    b.update(var_node=z(F, V) - 1, var_own=z(F, V), var_flags=z(F, V), var_type=z(F, V, TYPE_LEN),
             snap_cat=z(F, S, V, NUM_CAT), snap_seen=z(F, S, V), var_mask=torch.zeros(F, V),
             rel=torch.zeros(F, NUM_RELATIONS, V, V), prog_of=torch.tensor(prog_of))
    gold = {k: torch.full((F, V), IGNORE, dtype=torch.long) for k in ("layout", "display", "target", "primary")}
    gold["uncertain"] = torch.zeros(F, V, dtype=torch.long)
    for j, (f, sn) in enumerate(zip(fns, snaps)):
        v = f["V"]
        b["var_node"][j, :v], b["var_own"][j, :v] = f["node"].long(), f["own"].long()
        b["var_flags"][j, :v], b["var_type"][j, :v] = f["flags"].long(), f["type"].long()
        b["snap_cat"][j, :len(sn), :v] = f["cat"][sn].long()
        b["snap_seen"][j, :len(sn), :v] = f["seen"][sn].long()
        b["var_mask"][j, :v] = 1
        r = f["rels"]
        if len(r):
            i = r[:, :3].long()
            b["rel"][j, i[:, 0], i[:, 1], i[:, 2]] = r[:, 3]
        for k in gold if "gold" in f else ():
            if k not in f["gold"]:
                continue
            g = f["gold"][k].long()
            gold[k][j, :v] = torch.where(g == v, V, g) if k == "target" else g   # "none" is the last column
    b = {k: x.to(device, non_blocking=True) for k, x in b.items()}
    b["gold"], b["functions"] = {k: x.to(device) for k, x in gold.items()}, fns
    return b


def batches(data: List[dict], size: int, shuffle: bool) -> List[List[dict]]:
    """Batches of similar source length, so short programs are not padded to long ones."""
    order = list(data)
    if not shuffle:
        order.sort(key=lambda p: p["program"]["T"])
        return [order[i:i + size] for i in range(0, len(order), size)]
    random.shuffle(order)
    out = []
    for i in range(0, len(order), size * 32):
        chunk = sorted(order[i:i + size * 32], key=lambda p: p["program"]["T"])
        out += [chunk[j:j + size] for j in range(0, len(chunk), size)]
    random.shuffle(out)
    return out


def prefetch(progs: List[List[dict]], device, **kw):
    """collate() of each batch, prepared on one background thread while the GPU works on the last."""
    with ThreadPoolExecutor(1) as ex:      # one thread: the random draws keep their order
        ahead = deque()
        for p in progs:
            ahead.append(ex.submit(collate, p, device, **kw))
            if len(ahead) > 3:
                yield ahead.popleft().result()
        while ahead:
            yield ahead.popleft().result()


def class_weights(data: List[dict], key: str, n: int) -> torch.Tensor:
    """Inverse square-root class frequency, mean 1: rare layouts / displays count more."""
    counts = torch.ones(n)
    for d in data:
        for f in d["functions"]:
            g = f["gold"][key].long()
            counts += torch.bincount(g[g >= 0], minlength=n)
    w = counts.rsqrt()
    return w / w.mean()


