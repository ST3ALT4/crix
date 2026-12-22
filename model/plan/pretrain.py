#!/usr/bin/env python3
"""Pretrain the plan model's two encoders without labels, on traced programs.

  python3 pretrain.py --data DIR [DIR...] --out runs/pretrain

Three tasks, trained together:
  code    15% of the lexemes that are not symbols are hidden; predict them
  symbol  15% of the symbol occurrences are hidden; point at the symbol (data
          flow, without names)
  state   parts of the variables' runtime snapshots are hidden; predict them from
          the code, the other snapshots and the other variables (TRACED,
          arXiv 2306.07487)
Labels are never read. Validation programs are held out here too, so that
train.py's validation stays unseen.
"""
import argparse
import json
import os
import random
import time

import torch
import torch.nn as nn
import torch.nn.functional as F

from features import CAT_SIZES, LEX_VOCAB, batches, build, collate, prefetch, split
from model import CONFIGS, LEX_MASK, ROLE_MASK, PlanModel, save


class Tasks(nn.Module):
    def __init__(self, d: int):
        super().__init__()
        self.lex = nn.Sequential(nn.Linear(d, d), nn.GELU(), nn.LayerNorm(d))
        self.lex_bias = nn.Parameter(torch.zeros(LEX_VOCAB))
        self.q, self.k = nn.Linear(d, d), nn.Linear(d, d)
        self.state = nn.Sequential(nn.Linear(2 * d, d), nn.GELU(), nn.LayerNorm(d), nn.Linear(d, sum(CAT_SIZES)))


def mask(b: dict) -> dict:
    """Hides parts of a batch in place; returns what was hidden."""
    real = b["tok_mask"] > 0
    is_sym = b["tok_sym"] >= 0
    r = torch.rand_like(b["tok_mask"])
    lex = real & ~is_sym & (r < 0.15)
    sym = is_sym & (r < 0.15)
    gold = {"lex": (lex, b["tok_lex"][lex]), "sym": (sym, b["tok_sym"][sym])}
    b["tok_lex"] = b["tok_lex"].masked_fill(lex, LEX_MASK)
    b["tok_role"] = b["tok_role"].masked_fill(sym, ROLE_MASK)
    b["sym_masked"] = sym
    # snapshots: 15% of the cells, and 15% of the variables over the whole run
    seen = b["snap_seen"] > 0
    F_, S, V = seen.shape
    cell = seen & ((torch.rand(F_, S, V, device=seen.device) < 0.15) | (torch.rand(F_, 1, V, device=seen.device) < 0.15))
    gold["state"] = (cell, b["snap_cat"][cell])
    cats = torch.tensor(CAT_SIZES, device=seen.device)
    b["snap_cat"] = torch.where(cell[..., None], cats, b["snap_cat"])
    return gold


def losses(model: PlanModel, tasks: Tasks, b: dict) -> list:
    gold = mask(b)
    node_emb, tok = model.nodes(b)
    m, y = gold["lex"]
    h = tasks.lex(tok[m])
    l_lex = F.cross_entropy((h @ model.program.lex.weight[:LEX_VOCAB].t() + tasks.lex_bias).float(), y)
    m, y = gold["sym"]
    if m.any():
        s = (tasks.q(tok) @ tasks.k(node_emb).transpose(1, 2)) / tok.shape[-1] ** 0.5
        s = s.masked_fill(b["node_mask"][:, None, :] < 0.5, -1e4)
        l_sym = F.cross_entropy(s[m].float(), y)
    else:
        l_sym = l_lex * 0
    m, y = gold["state"]
    if m.any():
        x = model.variables(b, node_emb)
        f, s, v = m.nonzero(as_tuple=True)
        out = tasks.state(torch.cat([x[f, v], model.function.feats.order(s)], -1)).float().split(CAT_SIZES, -1)
        l_state = sum(F.cross_entropy(o, y[:, i]) for i, o in enumerate(out)) / len(CAT_SIZES)
    else:
        l_state = l_lex * 0
    return [l_lex, l_sym, l_state]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--data", nargs="+", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--size", default="full", choices=["small", "full"])   # Trace-BERT only
    ap.add_argument("--epochs", type=int, default=40)
    ap.add_argument("--programs", type=int, default=12)
    ap.add_argument("--lr", type=float, default=5e-4)
    ap.add_argument("--seed", type=int, default=0)
    args = ap.parse_args()
    random.seed(args.seed)
    torch.manual_seed(args.seed)
    if not torch.cuda.is_available():     # training runs on the GPU only (10-20x faster than this CPU)
        raise SystemExit("no CUDA GPU visible to PyTorch; not training on the CPU")
    device = "cuda"
    train, val = split([x for d in args.data for x in build(d)])
    model = PlanModel(CONFIGS[args.size]).to(device)
    tasks = Tasks(model.c.d).to(device)
    print(f"{len(train)} train / {len(val)} val programs, {sum(p.numel() for p in model.parameters()) / 1e6:.2f}M "
          f"parameters on {device}", flush=True)
    params = [*model.parameters(), *tasks.parameters()]
    opt = torch.optim.AdamW(params, lr=args.lr, weight_decay=0.01)
    per_epoch = -(-len(train) // args.programs)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, args.lr, total_steps=args.epochs * per_epoch, pct_start=0.05)
    amp = lambda: torch.autocast(device, dtype=torch.bfloat16, enabled=device == "cuda")  # noqa: E731
    os.makedirs(args.out, exist_ok=True)
    best = float("inf")
    with open(os.path.join(args.out, "log.jsonl"), "w") as log:
        for epoch in range(args.epochs):
            model.train(), tasks.train()
            t0, tot = time.time(), torch.zeros(3)
            for b in prefetch(batches(train, args.programs, shuffle=True), device, train=True, max_functions=4):
                with amp():
                    ls = losses(model, tasks, b)
                opt.zero_grad(set_to_none=True)
                sum(ls).backward()
                nn.utils.clip_grad_norm_(params, 1.0)
                opt.step()
                sched.step()
                tot += torch.stack(ls).detach().cpu()
            model.eval(), tasks.eval()
            v, state = torch.zeros(3), torch.get_rng_state()
            torch.manual_seed(0)                       # the same cells are hidden every epoch
            if device == "cuda":
                cuda_state = torch.cuda.get_rng_state()
                torch.cuda.manual_seed(0)
            vb = batches(val, args.programs, shuffle=False)
            with torch.no_grad(), amp():
                for progs in vb:
                    v += torch.stack(losses(model, tasks, collate(progs, device))).cpu()
            torch.set_rng_state(state)
            if device == "cuda":
                torch.cuda.set_rng_state(cuda_state)
            rec = {"epoch": epoch, "secs": round(time.time() - t0, 1),
                   "train": [round(x, 4) for x in (tot / per_epoch).tolist()],
                   "val": [round(x, 4) for x in (v / len(vb)).tolist()]}
            print(json.dumps(rec), flush=True)
            log.write(json.dumps(rec) + "\n")
            log.flush()
            if sum(rec["val"]) < best:
                best = sum(rec["val"])
                save(model, os.path.join(args.out, "pretrained.pt"), epoch=epoch, val=rec["val"])
    print(f"best validation loss {best:.4f} -> {args.out}/pretrained.pt")


if __name__ == "__main__":
    main()
