"""Staged relational GCN: the render-plan model without a program encoder.

It reads the same per-function inputs as model.PlanModel except the code
(no language-server symbols, so no program.onnx), and decides in stages:

  0  variable features    snapshots pooled over time, debugger type, fact flags (model.VariableFeatures)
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
import torch
import torch.nn as nn

from features import DISPLAYS, LAYOUTS, NUM_RELATIONS
from model import Config, Heads, VariableFeatures

EDGES = 2 * NUM_RELATIONS + 2     # every relation both ways, then target edges both ways
PASSES = 2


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
