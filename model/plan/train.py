#!/usr/bin/env python3
"""Train the render-plan model on labelled traces.

  python3 train.py --data DIR [DIR...] --size gcn --out runs/gcn
  python3 train.py --data DIR [DIR...] --init runs/pretrain/pretrained.pt --out runs/plan
      (DIRs hold labels/ and features/: leetcode/build_arena.py + autolabel.py)

--size picks the model: small / full (Trace-BERT, model.py) or gcn (the staged
relational GCN, gcn.py). Validation: 10% of the LeetCode problems, in every
language, the same for every seed (features.split).
"""
import argparse
import json
import os
import random
import time

import torch
import torch.nn.functional as F

from evaluate import overall, predict, score
from features import DISPLAYS, IGNORE, LAYOUTS, batches, build, class_weights, prefetch, split
from model import CONFIGS, load, make_model, save

CONTEXT_WEIGHT = 0.2    # a caller's variable is decided by its own function; here it is context
FIRST_PASS = 0.5        # gcn: weight of the first pass and of stages 1-2, against the final pass


def losses(out, b, w_layout, w_display, uncertain_weight=1.0):
    """[layout, display, target, primary] losses; entries of `out` may be None (a stage that does not predict it)."""
    layout, display, target, primary = (None if x is None else x.float() for x in out)
    g = b["gold"]
    own = torch.where(b["var_own"] > 0, 1.0, CONTEXT_WEIGHT)
    own = own * torch.where(g["uncertain"] > 0, uncertain_weight, 1.0)
    zero = b["var_mask"].sum() * 0

    def ce(logits, key, weight=None):
        if logits is None:
            return zero
        y = g[key]
        w = own * (y != IGNORE)
        if weight is not None:
            w = w * weight[y.clamp(min=0)]
        l = F.cross_entropy(logits.flatten(0, 1), y.flatten(), ignore_index=IGNORE, reduction="none").view_as(w)
        return (l * w).sum() / w.sum().clamp(min=1e-6)

    # the main structure: a choice among the function's visible variables
    l_pri = zero
    if primary is not None:
        p = primary.masked_fill(b["var_mask"] < 0.5, -1e4).log_softmax(-1)
        main = g["primary"] == 1
        has = main.any(-1)
        if has.any():
            l_pri = -(p.masked_fill(~main, -1e4).logsumexp(-1)[has]).mean()
    return [ce(layout, "layout", w_layout), ce(display, "display", w_display), 0.5 * ce(target, "target"), 0.5 * l_pri]


def model_losses(model, b, *w):
    """Trace-BERT: the four outputs. GCN: every stage and pass, the final pass weighted most."""
    if not hasattr(model, "stages"):
        return losses(model(b), b, *w)
    layout1, primary1, passes = model.stages(b)
    parts = [(FIRST_PASS, (layout1, None, None, primary1))]
    parts += [(FIRST_PASS, p) for p in passes[:-1]] + [(1.0, passes[-1])]
    total = [0.0] * 4
    for weight, out in parts:
        total = [t + weight * x for t, x in zip(total, losses(out, b, *w))]
    return total


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--data", nargs="+", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--size", default="full", choices=list(CONFIGS))
    ap.add_argument("--init", default="", help="pretrained.pt of pretrain.py (its size is used)")
    ap.add_argument("--init-lr", type=float, default=0.3, help="learning-rate factor of the pretrained layers")
    ap.add_argument("--epochs", type=int, default=20)
    ap.add_argument("--programs", type=int, default=8)
    ap.add_argument("--lr", type=float, default=4e-4)
    ap.add_argument("--seed", type=int, default=0)
    ap.add_argument("--uncertain-weight", type=float, default=0.3,
                    help="loss weight of labels the labeller marked uncertain (they are also left out of validation)")
    args = ap.parse_args()
    random.seed(args.seed)
    torch.manual_seed(args.seed)
    if not torch.cuda.is_available():     # training runs on the GPU only (10-20x faster than this CPU)
        raise SystemExit("no CUDA GPU visible to PyTorch; not training on the CPU")
    device = "cuda"
    train, val = split([x for d in args.data for x in build(d)])
    groups = {"leetcode": val}
    print(f"{len(train)} train / {' + '.join(f'{len(v)} {k}' for k, v in groups.items())} val programs", flush=True)

    model = load(args.init, device) if args.init else make_model(CONFIGS[args.size]).to(device)
    if args.init:      # the classifiers start fresh
        torch.manual_seed(args.seed)
        model.heads = type(model.heads)(model.c).to(device)
    enc = [p for n, p in model.named_parameters() if not n.startswith("heads.")]
    lrs = [args.lr * (args.init_lr if args.init else 1.0), args.lr]
    opt = torch.optim.AdamW([{"params": enc, "lr": lrs[0]}, {"params": model.heads.parameters(), "lr": lrs[1]}],
                            weight_decay=0.01)
    per_epoch = -(-len(train) // args.programs)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, lrs, total_steps=args.epochs * per_epoch, pct_start=0.1)
    w = [class_weights(train, k, n).to(device) for k, n in (("layout", len(LAYOUTS)), ("display", len(DISPLAYS)))]
    w.append(args.uncertain_weight)
    os.makedirs(args.out, exist_ok=True)
    best = -1.0
    with open(os.path.join(args.out, "log.jsonl"), "w") as log:
        for epoch in range(args.epochs):
            model.train()
            t0, tot = time.time(), torch.zeros(4)
            for b in prefetch(batches(train, args.programs, shuffle=True), device, train=True):
                with torch.autocast(device, dtype=torch.bfloat16, enabled=device == "cuda"):
                    ls = model_losses(model, b, *w)
                opt.zero_grad(set_to_none=True)
                sum(ls).backward()
                torch.nn.utils.clip_grad_norm_(model.parameters(), 1.0)
                opt.step()
                sched.step()
                tot += torch.stack(ls).detach().cpu()
            plans = predict(model, val, device)
            res = {k: score(v, plans, certain=True) for k, v in groups.items()}
            total = sum(overall(s) for s in res.values()) / len(res)
            rec = {"epoch": epoch, "secs": round(time.time() - t0, 1),
                   "loss": [round(x, 4) for x in (tot / per_epoch).tolist()], "score": round(total, 4),
                   "per_class": {c: round(f, 3) for s in res.values() for c, (f, _) in
                                 [*s["layout_per"].items(), *s["display_per"].items()]},
                   **{n: {k: round(s[k], 4) for k in ("layout_basic", "layout", "display", "target", "primary")} for n, s in res.items()}}
            print(json.dumps(rec), flush=True)
            log.write(json.dumps(rec) + "\n")
            log.flush()
            if total > best:
                best = total
                save(model, os.path.join(args.out, "best.pt"), epoch=epoch, val=rec)
    print(f"best validation score {best:.4f} -> {args.out}/best.pt")


if __name__ == "__main__":
    main()
