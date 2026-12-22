"""Render-plan model: which variables to draw, how, and what each marker points at.

Inputs are computed in C++ (src/model/plan_features.cpp) and dumped by
`crix-features --plan-inputs`; nothing here derives a feature from text.

Two parts, exported as two ONNX graphs (export_onnx.py):
  program   lexemes of the source (symbol occurrences anonymous: a slot id + role)
            -> transformer -> one vector per program-graph symbol, pooled over its
            occurrences, plus kind / parameter / declared type. Once per program.
  function  per variable: up to 16 snapshots of its runtime state, pooled over
            time, with its symbol's vector, fact flags and debugger type
            -> transformer whose attention is biased by the relations between
            the variables -> layout, display, target (pointer over the
            variables + "none"), primary. Once per function.
pretrain.py trains both without labels, train.py on labels.

gcn.py holds the other candidate, a staged relational GCN with no program
encoder; make_model() and load() handle both (Config.kind).
"""
from dataclasses import asdict, dataclass

import torch
import torch.nn as nn
import torch.nn.functional as F

from features import (CAT_SIZES, DISPLAYS, LAYOUTS, LEX_VOCAB, MAX_NODES, MAX_TOKENS, NUM_FLAGS,
                      NUM_RELATIONS, RUN_SNAPSHOTS, TOKEN_ROLES)

LEX_MASK, ROLE_MASK = LEX_VOCAB, TOKEN_ROLES   # extra rows, used by pretraining only
SLOT_NONE, SLOT_MASK = MAX_NODES, MAX_NODES + 1


@dataclass
class Config:
    kind: str = "bert"      # "bert" (PlanModel) or "gcn" (gcn.GCNModel)
    d: int = 192
    heads: int = 6
    program_layers: int = 4
    function_layers: int = 3
    ff: int = 768
    dropout: float = 0.1
    bases: int = 6          # gcn: shared weight matrices the relation weights are built from


CONFIGS = {"small": Config(d=128, heads=4, program_layers=2, function_layers=3, ff=256), "full": Config(),
           "gcn": Config(kind="gcn", d=128, heads=4, program_layers=0, function_layers=3, ff=256)}


class Layer(nn.Module):
    """Pre-norm transformer layer; `relations`: attention gets a learned bias per (relation, head)."""

    def __init__(self, c: Config, relations: int = 0):
        super().__init__()
        self.h, self.dk = c.heads, c.d // c.heads
        self.n1, self.n2 = nn.LayerNorm(c.d), nn.LayerNorm(c.d)
        self.qkv = nn.Linear(c.d, 3 * c.d)
        self.out = nn.Linear(c.d, c.d)
        self.ff = nn.Sequential(nn.Linear(c.d, c.ff), nn.GELU(), nn.Linear(c.ff, c.d))
        self.drop = nn.Dropout(c.dropout)
        self.rel = nn.Parameter(torch.zeros(relations, c.heads)) if relations else None

    def forward(self, x, mask, rel=None):
        # x [B, L, d]; mask [B, L] (1 = real); rel [B, R, L, L]
        B, L, _ = x.shape
        q, k, v = self.qkv(self.n1(x)).view(B, L, 3, self.h, self.dk).permute(2, 0, 3, 1, 4).unbind(0)
        bias = (mask[:, None, None, :] - 1.0) * 1e4
        if rel is not None:
            bias = bias + torch.einsum("brij,rh->bhij", rel, self.rel)
        y = F.scaled_dot_product_attention(q, k, v, attn_mask=bias.to(q.dtype))
        x = x + self.drop(self.out(y.transpose(1, 2).reshape(B, L, -1)))
        return x + self.drop(self.ff(self.n2(x)))


class ProgramEncoder(nn.Module):
    def __init__(self, c: Config):
        super().__init__()
        self.lex = nn.Embedding(LEX_VOCAB + 1, c.d)
        self.role = nn.Embedding(TOKEN_ROLES + 1, c.d)
        self.slot = nn.Embedding(MAX_NODES + 2, c.d)
        self.pos = nn.Embedding(MAX_TOKENS, c.d)
        self.layers = nn.ModuleList(Layer(c) for _ in range(c.program_layers))
        self.norm = nn.LayerNorm(c.d)
        self.kind = nn.Embedding(5, c.d)
        self.param = nn.Embedding(2, c.d)
        self.node = nn.Sequential(nn.Linear(3 * c.d, c.d), nn.GELU(), nn.Linear(c.d, c.d), nn.LayerNorm(c.d))

    def forward(self, tok_lex, tok_sym, tok_role, tok_mask, node_kind, node_param, node_hover, slot_perm,
                sym_masked=None):
        """(node vectors [B, N, d], token vectors [B, T, d]). sym_masked [B, T]: occurrences whose symbol is hidden."""
        T, N = tok_lex.shape[1], node_kind.shape[1]
        slot = torch.where(tok_sym >= 0, torch.gather(slot_perm, 1, tok_sym.clamp(min=0)),
                           torch.full_like(tok_sym, SLOT_NONE))
        seen = tok_mask
        if sym_masked is not None:
            slot = torch.where(sym_masked, SLOT_MASK, slot)
            seen = tok_mask * (~sym_masked).float()
        x = self.lex(tok_lex) + self.role(tok_role) + self.slot(slot) \
            + self.pos(torch.arange(T, device=tok_lex.device)[None, :])
        for layer in self.layers:
            x = layer(x, tok_mask)
        x = self.norm(x)
        # M[b, n, t] = token t is an occurrence of symbol n
        M = (tok_sym[:, None, :] == torch.arange(N, device=x.device)[None, :, None]).to(x.dtype) * seen[:, None, :]
        pooled = (M @ x) / M.sum(-1, keepdim=True).clamp(min=1.0)
        hm = (node_hover > 0).to(x.dtype)
        hover = (self.lex(node_hover) * hm[..., None]).sum(2) / hm.sum(2, keepdim=True).clamp(min=1.0)
        meta = self.kind(node_kind) + self.param(node_param)
        return self.node(torch.cat([pooled, hover, meta], -1)), x


class VariableFeatures(nn.Module):
    """What a variable is without its code: its runtime states pooled over time, its debugger type,
    its fact flags and whether this function declares it. Shared by both models."""

    def __init__(self, c: Config):
        super().__init__()
        self.h, self.dk = c.heads, c.d // c.heads
        self.cats = nn.ModuleList(nn.Embedding(n + 1, c.d) for n in CAT_SIZES)   # last row: masked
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


class FunctionEncoder(nn.Module):
    def __init__(self, c: Config):
        super().__init__()
        self.feats = VariableFeatures(c)
        self.no_node = nn.Parameter(torch.zeros(c.d))
        self.inp = nn.Sequential(nn.Linear(4 * c.d, c.d), nn.GELU(), nn.LayerNorm(c.d))
        self.layers = nn.ModuleList(Layer(c, NUM_RELATIONS) for _ in range(c.function_layers))
        self.norm = nn.LayerNorm(c.d)

    def forward(self, node_emb, var_node, var_own, var_flags, var_type, snap_cat, snap_seen, var_mask, rel):
        # node_emb [B, N, d]; var_* [B, V]; var_type [B, V, TYPE_LEN]; snap_cat [B, S, V, C]; snap_seen [B, S, V]
        has = (var_node >= 0).to(node_emb.dtype)[..., None]
        sym = torch.gather(node_emb, 1, var_node.clamp(min=0)[..., None].expand(-1, -1, node_emb.shape[-1]))
        sym = sym * has + self.no_node * (1 - has)
        x = self.inp(torch.cat([sym, self.feats(var_own, var_flags, var_type, snap_cat, snap_seen)], -1))
        for layer in self.layers:
            x = layer(x, var_mask, rel)
        return self.norm(x)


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


class PlanModel(nn.Module):
    def __init__(self, c: Config):
        super().__init__()
        self.c = c
        self.program = ProgramEncoder(c)
        self.function = FunctionEncoder(c)
        self.heads = Heads(c)

    def nodes(self, b):
        return self.program(b["tok_lex"], b["tok_sym"], b["tok_role"], b["tok_mask"], b["node_kind"], b["node_param"],
                            b["node_hover"], b["slot_perm"], b.get("sym_masked"))

    def variables(self, b, node_emb):
        return self.function(node_emb[b["prog_of"]], b["var_node"], b["var_own"], b["var_flags"], b["var_type"],
                             b["snap_cat"], b["snap_seen"], b["var_mask"], b["rel"])

    def forward(self, b):
        x = self.variables(b, self.nodes(b)[0])
        return self.heads(x, b["var_mask"], b["rel"])


def make_model(c: Config) -> nn.Module:
    if c.kind == "gcn":
        from gcn import GCNModel
        return GCNModel(c)
    return PlanModel(c)


def save(model: nn.Module, path: str, **extra):
    torch.save({"config": asdict(model.c), "state": model.state_dict(), **extra}, path)


def load(path: str, device: str = "cpu") -> nn.Module:
    ck = torch.load(path, map_location=device)
    m = make_model(Config(**ck["config"])).to(device)
    m.load_state_dict(ck["state"])
    return m.eval()
