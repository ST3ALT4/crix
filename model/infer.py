#!/usr/bin/env python3
"""
infer.py

Long-lived model sidecar for CRIX topology inference.
Reads JSON request from stdin: {"input": "var:head type:Node* ..."}
Writes JSON response to stdout: {"label": "LINKED_LIST"}
On any unrecognized label or fatal error, writes {"error": "..."} and exits.
"""

import json
import os
import sys
import torch
from transformers import AutoTokenizer, AutoModelForSeq2SeqLM
import transformers.tokenization_utils_tokenizers as tut
from tokenizers import AddedToken

# Monkey-patch to fix dict added_tokens in transformers 5.x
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

VALID_LABELS = {
    "GENERIC_SCALAR",
    "SEQUENCE_1D",
    "GRID_2D",
    "LINKED_LIST",
    "BINARY_TREE",
    "GENERAL_TREE",
    "GENERAL_GRAPH",
    "RECURSION_TREE",
    "STACK",
    "QUEUE",
    "HASH_MAP",
}

def main():
    model_dir = sys.argv[1] if len(sys.argv) > 1 else "model/fine_tuned"
    if not os.path.exists(model_dir):
        # Fall back to base model if fine_tuned not yet created
        model_dir = "Salesforce/codet5-small"

    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    sys.stderr.write(f"[infer.py] Loading model from {model_dir} on {device}...\n")
    sys.stderr.flush()

    try:
        tokenizer = AutoTokenizer.from_pretrained(model_dir)
        model = AutoModelForSeq2SeqLM.from_pretrained(model_dir)
        model.to(device)
        model.eval()
        sys.stderr.write("[infer.py] Model ready. Waiting for input...\n")
        sys.stderr.flush()
    except Exception as e:
        sys.stderr.write(f"[infer.py] Fatal error loading model: {e}\n")
        sys.stderr.flush()
        sys.exit(1)

    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            req = json.loads(line)
            inp_text = req.get("input", "")
            if not inp_text:
                resp = {"error": "empty input"}
                print(json.dumps(resp), flush=True)
                continue

            inputs = tokenizer(inp_text, return_tensors="pt", max_length=128, truncation=True)
            inputs = {k: v.to(device) for k, v in inputs.items()}

            with torch.no_grad():
                outputs = model.generate(**inputs, max_new_tokens=8)
                pred_label = tokenizer.decode(outputs[0], skip_special_tokens=True).strip().upper()

            if pred_label not in VALID_LABELS:
                # If output has extra punctuation or slight variation, try to match
                matched = None
                for valid in VALID_LABELS:
                    if valid in pred_label or pred_label in valid:
                        matched = valid
                        break
                if matched:
                    pred_label = matched
                else:
                    err_msg = f"unrecognised label: '{pred_label}'"
                    sys.stderr.write(f"[infer.py] Error: {err_msg}\n")
                    sys.stderr.flush()
                    print(json.dumps({"error": err_msg}), flush=True)
                    continue

            print(json.dumps({"label": pred_label}), flush=True)

        except Exception as e:
            err_msg = str(e)
            sys.stderr.write(f"[infer.py] Inference error: {err_msg}\n")
            sys.stderr.flush()
            print(json.dumps({"error": err_msg}), flush=True)

if __name__ == "__main__":
    main()
