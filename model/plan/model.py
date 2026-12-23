"""Render-plan model: which variables to draw, how, and what each marker points at.

A staged relational GCN. Inputs are computed in C++ (src/model/plan_features.cpp) and
dumped by `crix-features --plan-inputs`; it never sees the code or a name. Once per
function, over the function's variables, it decides in stages:

  0  variable features    snapshots pooled over time, debugger type, fact flags
  1  classifier           layout of each variable
  2  first guess at main  primary score, from the features and the layout
  3  relational GCN       layers over the 9 relations between the function's variables,
                          both directions, plus the targets of the previous pass; every
                          relation has its own weights, built from a few shared bases
                          (R-GCN, Schlichtkrull et al. 2018) -> layout, display, target, primary
  4  second pass          stage 3 again with the same weights, fed its own first answers
                          and their targets as edges, so that it can correct them

Stages pass probabilities, never hard choices, and are trained together
(train.py: stages() gives every stage's outputs).
"""
from dataclasses import asdict, dataclass, fields

import torch
import torch.nn as nn

from features import CAT_SIZES, DISPLAYS, LAYOUTS, LEX_VOCAB, NUM_FLAGS, NUM_RELATIONS, RUN_SNAPSHOTS

EDGES = 2 * NUM_RELATIONS + 2     # every relation both ways, then target edges both ways
PASSES = 2


@dataclass
class Config:
    d: int = 128
    heads: int = 4          # of the pooling over snapshots
    function_layers: int = 3
    ff: int = 256
    dropout: float = 0.1
    bases: int = 6          # shared weight matrices the relation weights are built from


class VariableFeatures(nn.Module):
    """What a variable is without its code: its runtime states pooled over time, its debugger type,
    its fact flags and whether this function declares it."""

    def __init__(self, c: Config):
        super().__init__()
        self.h, self.dk = c.heads, c.d // c.heads
        self.cats = nn.ModuleList(nn.Embedding(n + 1, c.d) for n in CAT_SIZES)   # + a spare row
        self.order = nn.Embedding(RUN_SNAPSHOTS, c.d)
        self.snap = nn.Sequential(nn.LayerNorm(c.d), nn.Linear(c.d, c.d), nn.GELU(), nn.Linear(c.d, c.d + c.heads))
        self.flags = nn.Linear(NUM_FLAGS, c.d)
        self.own = nn.Embedding(2, c.d)
        self.type_emb = nn.Embedding(LEX_VOCAB, c.d)

    def forward(self, var_own, var_flags, var_type, snap_cat, snap_seen):
        """[B, V, 3d]: state, type, flags. var_* [B, V]; var_type [B, V, TYPE_LEN]; snap_cat [B, S, V, C]."""
        B, S, V, _ = snap_cat.shape
        # a variable over time: each head picks the snapshots that tell it most
        s = sum(emb(snap_cat[..., i]) for i, emb in enumerate(self.cats))
        s = self.snap(s + self.order(torch.arange(S, device=s.device))[None, :, None, :])
        val, score = s[..., :-self.h].view(B, S, V, self.h, self.dk), s[..., -self.h:]
        score = score + (snap_seen[..., None].to(score.dtype) - 1.0) * 1e4
        state = (val * score.softmax(1)[..., None]).sum(1).reshape(B, V, -1)
        bits = torch.stack([torch.div(var_flags, 2 ** k, rounding_mode="floor") % 2 for k in range(NUM_FLAGS)], -1)
        tm = (var_type > 0).to(state.dtype)
        typ = (self.type_emb(var_type) * tm[..., None]).sum(2) / tm.sum(2, keepdim=True).clamp(min=1.0)
        return torch.cat([state, typ, self.flags(bits.to(state.dtype)) + self.own(var_own)], -1)


class Heads(nn.Module):
    """The four decisions."""

    def __init__(self, c: Config):
        super().__init__()
        mlp = lambda n: nn.Sequential(nn.Linear(c.d, c.d), nn.GELU(), nn.Dropout(c.dropout), nn.Linear(c.d, n))  # noqa: E731
        self.layout, self.display, self.primary = mlp(len(LAYOUTS)), mlp(len(DISPLAYS)), mlp(1)
        self.tq, self.tk = nn.Linear(c.d, c.d), nn.Linear(c.d, c.d)
        self.t_none = nn.Linear(c.d, 1)
        self.t_rel = nn.Linear(NUM_RELATIONS, 1)

    def forward(self, x, var_mask, rel):
        t = (self.tq(x) @ self.tk(x).transpose(1, 2)) / x.shape[-1] ** 0.5 + self.t_rel(rel.permute(0, 2, 3, 1))[..., 0]
        eye = torch.eye(x.shape[1], device=x.device)[None]
        t = t.masked_fill((var_mask[:, None, :] < 0.5) | (eye > 0.5), -1e4)
        return self.layout(x), self.display(x), torch.cat([t, self.t_none(x)], -1), self.primary(x)[..., 0]


def mlp(d: int, n: int, dropout: float, inp: int = 0) -> nn.Sequential:
    return nn.Sequential(nn.Linear(inp or d, d), nn.GELU(), nn.Dropout(dropout), nn.Linear(d, n))


def masked_softmax(score, mask):
    """Softmax over a function's real variables. score, mask [F, V]."""
    return score.float().masked_fill(mask < 0.5, -1e4).softmax(-1)


class RelGraphLayer(nn.Module):
    """h_i += W0 h_i + sum over edge types e and neighbours j of A_e[i, j] W_e h_j + a summary of all variables."""

    def __init__(self, c: Config):
        super().__init__()
        self.norm = nn.LayerNorm(c.d)
        self.self_lin = nn.Linear(c.d, c.d)
        self.ctx = nn.Linear(c.d, c.d)        # variables with no relation still see the function's others
        self.bases = nn.Parameter(torch.randn(c.bases, c.d, c.d) * c.d ** -0.5)
        self.coef = nn.Parameter(torch.randn(EDGES, c.bases) * c.bases ** -0.5)
        self.out = nn.Sequential(nn.GELU(), nn.Linear(c.d, c.d))
        self.ff = nn.Sequential(nn.LayerNorm(c.d), nn.Linear(c.d, c.ff), nn.GELU(), nn.Linear(c.ff, c.d))
        self.drop = nn.Dropout(c.dropout)

    def forward(self, h, A, mask):
        # h [F, V, d]; A [F, EDGES, V, V], rows normalised; mask [F, V]
        u = self.norm(h)
        agg = torch.einsum("feij,fjd->feid", A.to(u.dtype), u)
        agg = torch.einsum("feid,eb->fbid", agg, self.coef.to(u.dtype))
        msg = torch.einsum("fbid,bdk->fik", agg, self.bases.to(u.dtype))
        m = mask[..., None].to(u.dtype)
        ctx = (u * m).sum(1, keepdim=True) / m.sum(1, keepdim=True).clamp(min=1.0)
        h = h + self.drop(self.out(self.self_lin(u) + msg + self.ctx(ctx)))
        return (h + self.drop(self.ff(h))) * m


class GCNModel(nn.Module):
    def __init__(self, c: Config):
        super().__init__()
        self.c = c
        L, D = len(LAYOUTS), len(DISPLAYS)
        self.feats = VariableFeatures(c)
        self.inp = nn.Sequential(nn.Linear(3 * c.d, c.d), nn.GELU(), nn.LayerNorm(c.d))
        self.layout1 = mlp(c.d, L, c.dropout)
        self.primary1 = mlp(c.d, 1, c.dropout, inp=c.d + L)
        self.answers = nn.Linear(L + D + 2, c.d)   # layout, display, primary and "no target" probabilities
        self.passes = nn.Embedding(PASSES, c.d)
        self.layers = nn.ModuleList(RelGraphLayer(c) for _ in range(c.function_layers))
        self.norm = nn.LayerNorm(c.d)
        self.heads = Heads(c)

    def stages(self, b):
        """(stage-1 layout [F, V, L], stage-2 primary [F, V], one (layout, display, target, primary) per pass)."""
        mask, rel = b["var_mask"], b["rel"]
        F, V = mask.shape
        x = self.inp(self.feats(b["var_own"], b["var_flags"], b["var_type"], b["snap_cat"], b["snap_seen"]))
        layout1 = self.layout1(x)
        p_layout = layout1.float().softmax(-1)
        primary1 = self.primary1(torch.cat([x, p_layout.to(x.dtype)], -1))[..., 0]
        zeros = mask.new_zeros(F, V, 1)
        answers = torch.cat([p_layout, zeros.expand(-1, -1, len(DISPLAYS)), masked_softmax(primary1, mask)[..., None],
                             zeros], -1)
        target = mask.new_zeros(F, V, V)
        both = mask[:, :, None] * mask[:, None, :]
        passes = []
        for k in range(PASSES):
            A = torch.cat([rel, rel.transpose(-1, -2), target[:, None], target.transpose(-1, -2)[:, None]], 1)
            A = A / A.sum(-1, keepdim=True).clamp(min=1.0)
            h = x + self.answers(answers.to(x.dtype)) + self.passes.weight[k]
            for layer in self.layers:
                h = layer(h, A, mask)
            out = self.heads(self.norm(h), mask, rel)
            passes.append(out)
            layout, display, t, primary = out
            p_target = t.float().softmax(-1)
            target = p_target[..., :V] * both
            answers = torch.cat([layout.float().softmax(-1), display.float().softmax(-1),
                                 masked_softmax(primary, mask)[..., None], p_target[..., V:]], -1)
        return layout1, primary1, passes

    def forward(self, b):
        return self.stages(b)[2][-1]


def save(model: nn.Module, path: str, **extra):
    torch.save({"config": asdict(model.c), "state": model.state_dict(), **extra}, path)


def load(path: str, device: str = "cpu") -> nn.Module:
    ck = torch.load(path, map_location=device)
    known = {f.name for f in fields(Config)}     # older checkpoints also name the kind of model
    m = GCNModel(Config(**{k: v for k, v in ck["config"].items() if k in known})).to(device)
    m.load_state_dict(ck["state"])
    return m.eval()
