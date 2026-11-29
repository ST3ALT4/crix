#!/usr/bin/env python3
"""
train.py

Fine-tunes Salesforce/codet5-small on LeetCode DSA topology classification.
Outputs trained model and tokenizer to model/fine_tuned/
"""

import argparse
import json
import os
import sys
import torch
from torch.utils.data import Dataset, DataLoader
from torch.optim import AdamW
from transformers import (
    AutoTokenizer,
    AutoModelForSeq2SeqLM,
    get_linear_schedule_with_warmup,
)
import transformers.tokenization_utils_tokenizers as tut
from tokenizers import AddedToken

# Monkey-patch to fix dict added_tokens in newer transformers/tokenizers versions
_orig_add_tokens = tut.PreTrainedTokenizerFast._add_tokens
def _patched_add_tokens(self, new_tokens, special_tokens=False):
    fixed = []
    for x in new_tokens:
        if isinstance(x, dict):
            fixed.append(
                AddedToken(
                    x["content"],
                    single_word=x.get("single_word", False),
                    lstrip=x.get("lstrip", False),
                    rstrip=x.get("rstrip", False),
                    normalized=x.get("normalized", True),
                )
            )
        else:
            fixed.append(x)
    return _orig_add_tokens(self, fixed, special_tokens=special_tokens)
tut.PreTrainedTokenizerFast._add_tokens = _patched_add_tokens


class TopologyDataset(Dataset):
    def __init__(self, data_path: str, tokenizer, max_input_len=128, max_target_len=8):
        self.samples = []
        with open(data_path, "r", encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if line:
                    self.samples.append(json.loads(line))
        self.tokenizer = tokenizer
        self.max_input_len = max_input_len
        self.max_target_len = max_target_len

    def __len__(self):
        return len(self.samples)

    def __getitem__(self, idx):
        item = self.samples[idx]
        inp_text = item["input"]
        lbl_text = item["label"]

        inp_enc = self.tokenizer(
            inp_text,
            max_length=self.max_input_len,
            padding="max_length",
            truncation=True,
            return_tensors="pt",
        )
        lbl_enc = self.tokenizer(
            lbl_text,
            max_length=self.max_target_len,
            padding="max_length",
            truncation=True,
            return_tensors="pt",
        )

        labels = lbl_enc["input_ids"].squeeze(0)
        # Replace padding token id's of the label by -100 so it doesn't calculate loss
        labels[labels == self.tokenizer.pad_token_id] = -100

        return {
            "input_ids": inp_enc["input_ids"].squeeze(0),
            "attention_mask": inp_enc["attention_mask"].squeeze(0),
            "labels": labels,
        }


def main():
    parser = argparse.ArgumentParser(description="Fine-tune CodeT5-small on DSA topology")
    parser.add_argument("--data", default="model/data/dataset_aug.jsonl", help="Dataset path")
    parser.add_argument("--epochs", type=int, default=5, help="Number of training epochs")
    parser.add_argument("--batch-size", type=int, default=16, help="Batch size")
    parser.add_argument("--lr", type=float, default=3e-4, help="Learning rate")
    parser.add_argument("--out-dir", default="model/fine_tuned", help="Output directory")
    args = parser.parse_args()

    if not os.path.exists(args.data):
        fallback = "model/data/dataset.jsonl"
        if os.path.exists(fallback):
            print(f"File {args.data} not found, falling back to {fallback}")
            args.data = fallback
        else:
            print(f"Error: dataset file {args.data} not found!", file=sys.stderr)
            sys.exit(1)

    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    print(f"Training on device: {device}")

    model_name = "Salesforce/codet5-small"
    print(f"Loading base model and tokenizer: {model_name}...")
    tokenizer = AutoTokenizer.from_pretrained(model_name)
    model = AutoModelForSeq2SeqLM.from_pretrained(model_name)
    model.to(device)

    dataset = TopologyDataset(args.data, tokenizer)
    train_size = int(0.9 * len(dataset))
    eval_size = len(dataset) - train_size
    train_ds, eval_ds = torch.utils.data.random_split(dataset, [train_size, eval_size])

    train_loader = DataLoader(train_ds, batch_size=args.batch_size, shuffle=True)
    eval_loader = DataLoader(eval_ds, batch_size=args.batch_size, shuffle=False)

    print(f"Total samples: {len(dataset)} | Train: {len(train_ds)} | Eval: {len(eval_ds)}")

    optimizer = AdamW(model.parameters(), lr=args.lr, weight_decay=0.01)
    total_steps = len(train_loader) * args.epochs
    scheduler = get_linear_schedule_with_warmup(
        optimizer, num_warmup_steps=int(0.1 * total_steps), num_training_steps=total_steps
    )

    for epoch in range(1, args.epochs + 1):
        model.train()
        total_train_loss = 0.0
        for step, batch in enumerate(train_loader):
            input_ids = batch["input_ids"].to(device)
            attention_mask = batch["attention_mask"].to(device)
            labels = batch["labels"].to(device)

            optimizer.zero_grad()
            outputs = model(
                input_ids=input_ids,
                attention_mask=attention_mask,
                labels=labels,
            )
            loss = outputs.loss
            loss.backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), max_norm=1.0)
            optimizer.step()
            scheduler.step()

            total_train_loss += loss.item()

        avg_train_loss = total_train_loss / len(train_loader)

        # Evaluation
        model.eval()
        total_eval_loss = 0.0
        correct = 0
        total_eval_samples = 0
        with torch.no_grad():
            for batch in eval_loader:
                input_ids = batch["input_ids"].to(device)
                attention_mask = batch["attention_mask"].to(device)
                labels = batch["labels"].to(device)

                outputs = model(
                    input_ids=input_ids,
                    attention_mask=attention_mask,
                    labels=labels,
                )
                total_eval_loss += outputs.loss.item()

                # Generate predictions
                preds = model.generate(input_ids=input_ids, attention_mask=attention_mask, max_new_tokens=8)
                pred_texts = tokenizer.batch_decode(preds, skip_special_tokens=True)

                # Decode gold labels
                gold_ids = labels.clone()
                gold_ids[gold_ids == -100] = tokenizer.pad_token_id
                gold_texts = tokenizer.batch_decode(gold_ids, skip_special_tokens=True)

                for p, g in zip(pred_texts, gold_texts):
                    if p.strip().upper() == g.strip().upper():
                        correct += 1
                    total_eval_samples += 1

        avg_eval_loss = total_eval_loss / len(eval_loader)
        eval_acc = (correct / total_eval_samples) * 100 if total_eval_samples > 0 else 0.0

        print(
            f"Epoch {epoch}/{args.epochs} | Train Loss: {avg_train_loss:.4f} | "
            f"Eval Loss: {avg_eval_loss:.4f} | Eval Accuracy: {eval_acc:.1f}%"
        )

    print(f"Saving fine-tuned model to {args.out_dir}...")
    os.makedirs(args.out_dir, exist_ok=True)
    model.save_pretrained(args.out_dir)
    tokenizer.save_pretrained(args.out_dir)
    print("Fine-tuning completed successfully!")


if __name__ == "__main__":
    main()
