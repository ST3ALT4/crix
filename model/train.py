#!/usr/bin/env python3
"""
train.py

Trains lightweight PyTorch MLPs on CRIX's name-free behavioral/structural features:
  1. TopologyMLP: classifies each variable into 11 DSATopology classes.
  2. RoleMLP:     classifies each variable into 5 tracking roles
                  (PRIMARY_ROOT, TRAVERSAL_CURSOR, INDEX_CURSOR, WINDOW_BOUND, SCRATCH_OR_ACCUM).

Outputs to model/fine_tuned/:
  - topology_mlp.pt, weights.npz, config.json
  - role_mlp.pt, role_weights.npz, role_config.json
"""

import argparse
import json
import os
import random
import sys
from collections import Counter, defaultdict
from typing import Dict, List, Tuple

import numpy as np
import torch
import torch.nn as nn
from torch.utils.data import DataLoader, TensorDataset

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

from features import (  # noqa: E402
    FEATURE_DIM,
    LABEL_TO_IDX,
    ROLE_FEATURE_DIM,
    ROLE_TO_IDX,
    VALID_LABELS,
    VALID_ROLES,
    encode_batch,
    encode_role_features,
)


class TopologyMLP(nn.Module):
    def __init__(self, in_dim: int = FEATURE_DIM, hidden_dim: int = 64, num_classes: int = len(VALID_LABELS)):
        super().__init__()
        self.net = nn.Sequential(
            nn.Linear(in_dim, hidden_dim),
            nn.ReLU(),
            nn.Dropout(0.1),
            nn.Linear(hidden_dim, hidden_dim),
            nn.ReLU(),
            nn.Linear(hidden_dim, num_classes),
        )

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        return self.net(x)


def load_deduplicated_dataset(path: str) -> List[Tuple[str, int]]:
    seen = set()
    rows: List[Tuple[str, int]] = []
    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            item = json.loads(line)
            inp = item["input"].strip()
            lbl = item["label"].strip().upper()
            if lbl not in LABEL_TO_IDX or inp in seen:
                continue
            seen.add(inp)
            rows.append((inp, LABEL_TO_IDX[lbl]))
    return rows


def load_deduplicated_role_dataset(path: str) -> List[Tuple[str, str, int]]:
    seen = set()
    rows: List[Tuple[str, str, int]] = []
    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            item = json.loads(line)
            topo_inp = item["topo_input"].strip()
            role_inp = item["role_input"].strip()
            lbl = item["label"].strip().upper()
            key = (topo_inp, role_inp)
            if lbl not in ROLE_TO_IDX or key in seen:
                continue
            seen.add(key)
            rows.append((topo_inp, role_inp, ROLE_TO_IDX[lbl]))
    return rows


def stratified_split(
    rows: List[tuple],
    label_idx_pos: int,
    train_ratio: float = 0.70,
    val_ratio: float = 0.15,
    seed: int = 42,
) -> Tuple[List[tuple], List[tuple], List[tuple]]:
    rng = random.Random(seed)
    by_class: Dict[int, List[tuple]] = defaultdict(list)
    for row in rows:
        by_class[row[label_idx_pos]].append(row)

    train, val, test = [], [], []
    for cls_idx in sorted(by_class.keys()):
        items = list(by_class[cls_idx])
        rng.shuffle(items)
        n = len(items)
        n_train = max(1, int(n * train_ratio))
        n_val = max(1, int(n * val_ratio))
        train.extend(items[:n_train])
        val.extend(items[n_train : n_train + n_val])
        test.extend(items[n_train + n_val :])

    rng.shuffle(train)
    rng.shuffle(val)
    rng.shuffle(test)
    return train, val, test


def compute_macro_f1(y_true: np.ndarray, y_pred: np.ndarray, num_classes: int) -> float:
    f1s = []
    for c in range(num_classes):
        tp = int(np.sum((y_true == c) & (y_pred == c)))
        fp = int(np.sum((y_true != c) & (y_pred == c)))
        fn = int(np.sum((y_true == c) & (y_pred != c)))
        denom = 2 * tp + fp + fn
        f1s.append((2.0 * tp / denom) if denom > 0 else 0.0)
    return float(np.mean(f1s))


def export_numpy_weights(model: TopologyMLP, out_npz: str) -> None:
    arrays = {}
    linear_idx = 0
    for module in model.net:
        if isinstance(module, nn.Linear):
            arrays[f"W{linear_idx}"] = module.weight.detach().cpu().numpy().astype(np.float32)
            arrays[f"b{linear_idx}"] = module.bias.detach().cpu().numpy().astype(np.float32)
            linear_idx += 1
    np.savez(out_npz, **arrays)


def cleanup_legacy_codet5_files(out_dir: str) -> None:
    legacy_files = [
        "model.safetensors",
        "tokenizer.json",
        "tokenizer_config.json",
        "generation_config.json",
    ]
    for fname in legacy_files:
        fpath = os.path.join(out_dir, fname)
        if os.path.exists(fpath):
            os.remove(fpath)


def train_mlp(
    X_train_raw: np.ndarray,
    y_train: np.ndarray,
    X_val_raw: np.ndarray,
    y_val: np.ndarray,
    X_test_raw: np.ndarray,
    y_test: np.ndarray,
    labels: List[str],
    hidden_dim: int,
    epochs: int,
    batch_size: int,
    lr: float,
    seed: int,
    label_tag: str,
):
    torch.manual_seed(seed)
    np.random.seed(seed)

    mean = X_train_raw.mean(axis=0)
    std = np.where(X_train_raw.std(axis=0) < 1e-6, 1.0, X_train_raw.std(axis=0))

    X_train = (X_train_raw - mean) / std
    X_val = (X_val_raw - mean) / std
    X_test = (X_test_raw - mean) / std

    counts = Counter(y_train.tolist())
    total = len(y_train)
    num_classes = len(labels)
    weights = torch.tensor(
        [total / (num_classes * max(1, counts[i])) for i in range(num_classes)],
        dtype=torch.float32,
    )

    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    print(f"Training {label_tag} on {device} (in_dim={X_train.shape[1]}, classes={num_classes})...")

    model = TopologyMLP(in_dim=X_train.shape[1], hidden_dim=hidden_dim, num_classes=num_classes).to(device)
    criterion = nn.CrossEntropyLoss(weight=weights.to(device))
    optimizer = torch.optim.AdamW(model.parameters(), lr=lr, weight_decay=1e-4)
    scheduler = torch.optim.lr_scheduler.CosineAnnealingLR(optimizer, T_max=epochs)

    train_loader = DataLoader(
        TensorDataset(torch.from_numpy(X_train), torch.from_numpy(y_train)),
        batch_size=batch_size,
        shuffle=True,
    )

    best_val_f1 = -1.0
    best_state = None
    X_val_t = torch.from_numpy(X_val).to(device)

    for epoch in range(1, epochs + 1):
        model.train()
        total_loss = 0.0
        for bx, by in train_loader:
            bx, by = bx.to(device), by.to(device)
            optimizer.zero_grad()
            logits = model(bx)
            loss = criterion(logits, by)
            loss.backward()
            optimizer.step()
            total_loss += loss.item()
        scheduler.step()

        model.eval()
        with torch.no_grad():
            val_preds = model(X_val_t).argmax(dim=1).cpu().numpy()
        val_acc = float(np.mean(val_preds == y_val)) * 100.0
        val_f1 = compute_macro_f1(y_val, val_preds, num_classes) * 100.0

        if val_f1 >= best_val_f1:
            best_val_f1 = val_f1
            best_state = {k: v.detach().cpu().clone() for k, v in model.state_dict().items()}

        if epoch == 1 or epoch % 10 == 0 or epoch == epochs:
            avg_loss = total_loss / max(1, len(train_loader))
            print(
                f"  Epoch {epoch:2d}/{epochs} | Loss: {avg_loss:.4f} | "
                f"Val Acc: {val_acc:.2f}% | Val Macro-F1: {val_f1:.2f}%"
            )

    if best_state is not None:
        model.load_state_dict(best_state)
    model.to("cpu").eval()

    with torch.no_grad():
        test_preds = model(torch.from_numpy(X_test)).argmax(dim=1).numpy()
    test_acc = float(np.mean(test_preds == y_test)) * 100.0
    test_f1 = compute_macro_f1(y_test, test_preds, num_classes) * 100.0
    print(f"  {label_tag} Held-out Test | Accuracy: {test_acc:.2f}% | Macro-F1: {test_f1:.2f}%")

    return model, mean, std, best_val_f1, test_acc, test_f1


def train_topology_task(args) -> TopologyMLP:
    data_path = args.data
    if not os.path.exists(data_path):
        fallback = "model/data/dataset.jsonl"
        if os.path.exists(fallback):
            print(f"File {data_path} not found, falling back to {fallback}")
            data_path = fallback
        else:
            print(f"Error: dataset file {data_path} not found!", file=sys.stderr)
            sys.exit(1)

    rows = load_deduplicated_dataset(data_path)
    train_rows, val_rows, test_rows = stratified_split(rows, label_idx_pos=1, seed=args.seed)
    print(f"[TopologyMLP] Unique samples: {len(rows)} | Train: {len(train_rows)} | Val: {len(val_rows)} | Test: {len(test_rows)}")

    X_train_raw = encode_batch([r[0] for r in train_rows])
    y_train = np.array([r[1] for r in train_rows], dtype=np.int64)
    X_val_raw = encode_batch([r[0] for r in val_rows])
    y_val = np.array([r[1] for r in val_rows], dtype=np.int64)
    X_test_raw = encode_batch([r[0] for r in test_rows])
    y_test = np.array([r[1] for r in test_rows], dtype=np.int64)

    model, mean, std, val_f1, test_acc, test_f1 = train_mlp(
        X_train_raw, y_train, X_val_raw, y_val, X_test_raw, y_test,
        VALID_LABELS, args.hidden_dim, args.epochs, args.batch_size, args.lr, args.seed, "TopologyMLP"
    )

    os.makedirs(args.out_dir, exist_ok=True)
    cleanup_legacy_codet5_files(args.out_dir)

    pt_path = os.path.join(args.out_dir, "topology_mlp.pt")
    npz_path = os.path.join(args.out_dir, "weights.npz")
    cfg_path = os.path.join(args.out_dir, "config.json")

    torch.save(
        {
            "state_dict": model.state_dict(),
            "in_dim": FEATURE_DIM,
            "hidden_dim": args.hidden_dim,
            "num_classes": len(VALID_LABELS),
            "labels": VALID_LABELS,
            "mean": mean.tolist(),
            "std": std.tolist(),
        },
        pt_path,
    )
    export_numpy_weights(model, npz_path)

    config = {
        "model_type": "topology_mlp",
        "in_dim": FEATURE_DIM,
        "hidden_dim": args.hidden_dim,
        "num_classes": len(VALID_LABELS),
        "labels": VALID_LABELS,
        "mean": mean.tolist(),
        "std": std.tolist(),
        "metrics": {
            "val_macro_f1": round(val_f1, 4),
            "test_accuracy": round(test_acc, 4),
            "test_macro_f1": round(test_f1, 4),
        },
    }
    with open(cfg_path, "w", encoding="utf-8") as f:
        json.dump(config, f, indent=2)
    print(f"Saved TopologyMLP artifacts to {args.out_dir}/")
    return model


def train_role_task(args) -> None:
    if not os.path.exists(args.role_data):
        print(f"Error: role dataset file {args.role_data} not found!", file=sys.stderr)
        sys.exit(1)

    cfg_path = os.path.join(args.out_dir, "config.json")
    pt_path = os.path.join(args.out_dir, "topology_mlp.pt")
    if not os.path.exists(cfg_path) or not os.path.exists(pt_path):
        print("Error: TopologyMLP must be trained before RoleMLP!", file=sys.stderr)
        sys.exit(1)

    with open(cfg_path, "r", encoding="utf-8") as f:
        topo_cfg = json.load(f)
    topo_mean = np.array(topo_cfg["mean"], dtype=np.float32)
    topo_std = np.array(topo_cfg["std"], dtype=np.float32)

    ckpt = torch.load(pt_path, map_location="cpu", weights_only=True)
    topo_model = TopologyMLP(ckpt["in_dim"], ckpt["hidden_dim"], ckpt["num_classes"])
    topo_model.load_state_dict(ckpt["state_dict"])
    topo_model.eval()

    rows = load_deduplicated_role_dataset(args.role_data)
    train_rows, val_rows, test_rows = stratified_split(rows, label_idx_pos=2, seed=args.seed)
    print(f"[RoleMLP] Unique samples: {len(rows)} | Train: {len(train_rows)} | Val: {len(val_rows)} | Test: {len(test_rows)}")

    def build_role_matrix(subset):
        topo_x = (encode_batch([r[0] for r in subset]) - topo_mean) / topo_std
        with torch.no_grad():
            probs = torch.softmax(topo_model(torch.from_numpy(topo_x)), dim=1).numpy()
        feats = [encode_role_features(r[0], r[1], probs[i]) for i, r in enumerate(subset)]
        return np.stack(feats, axis=0), np.array([r[2] for r in subset], dtype=np.int64)

    X_train_raw, y_train = build_role_matrix(train_rows)
    X_val_raw, y_val = build_role_matrix(val_rows)
    X_test_raw, y_test = build_role_matrix(test_rows)

    role_model, mean, std, val_f1, test_acc, test_f1 = train_mlp(
        X_train_raw, y_train, X_val_raw, y_val, X_test_raw, y_test,
        VALID_ROLES, args.hidden_dim, args.epochs, args.batch_size, args.lr, args.seed, "RoleMLP"
    )

    role_pt = os.path.join(args.out_dir, "role_mlp.pt")
    role_npz = os.path.join(args.out_dir, "role_weights.npz")
    role_cfg_path = os.path.join(args.out_dir, "role_config.json")

    torch.save(
        {
            "state_dict": role_model.state_dict(),
            "in_dim": ROLE_FEATURE_DIM,
            "hidden_dim": args.hidden_dim,
            "num_classes": len(VALID_ROLES),
            "labels": VALID_ROLES,
            "mean": mean.tolist(),
            "std": std.tolist(),
        },
        role_pt,
    )
    export_numpy_weights(role_model, role_npz)

    role_config = {
        "model_type": "role_mlp",
        "in_dim": ROLE_FEATURE_DIM,
        "hidden_dim": args.hidden_dim,
        "num_classes": len(VALID_ROLES),
        "labels": VALID_ROLES,
        "mean": mean.tolist(),
        "std": std.tolist(),
        "metrics": {
            "val_macro_f1": round(val_f1, 4),
            "test_accuracy": round(test_acc, 4),
            "test_macro_f1": round(test_f1, 4),
        },
    }
    with open(role_cfg_path, "w", encoding="utf-8") as f:
        json.dump(role_config, f, indent=2)
    print(f"Saved RoleMLP artifacts to {args.out_dir}/")


def main():
    parser = argparse.ArgumentParser(description="Train lightweight TopologyMLP and RoleMLP classifiers")
    parser.add_argument("--task", choices=["topology", "role", "both"], default="both")
    parser.add_argument("--data", default="model/data/dataset_aug.jsonl", help="Topology dataset path")
    parser.add_argument("--role-data", default="model/data/role_dataset.jsonl", help="Role dataset path")
    parser.add_argument("--epochs", type=int, default=40, help="Number of training epochs")
    parser.add_argument("--batch-size", type=int, default=64, help="Batch size")
    parser.add_argument("--lr", type=float, default=2e-3, help="Learning rate")
    parser.add_argument("--hidden-dim", type=int, default=64, help="MLP hidden dimension")
    parser.add_argument("--seed", type=int, default=42, help="Random seed")
    parser.add_argument("--out-dir", default="model/fine_tuned", help="Output directory")
    args = parser.parse_args()

    if args.task in ("topology", "both"):
        train_topology_task(args)
    if args.task in ("role", "both"):
        train_role_task(args)


if __name__ == "__main__":
    main()
