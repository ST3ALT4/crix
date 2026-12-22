# LeetCode training corpus

Real DSA answers (C, C++, Rust, Go, Python) for CRIX training, traced exactly as a user's Arena run.

Data comes from [doocs/leetcode](https://github.com/doocs/leetcode) via the Hugging Face dataset
`olegshulyakov/doocs-leetcode-solutions`, licensed **CC-BY-SA-4.0**. It is downloaded by
`fetch_leetcode.py` into `data/` (git-ignored) and is **never committed**, nor are the traces made from it.
Downloaded files are untrusted: parquet is read by `python3 -I _read_parquet.py`, which lives outside `data/raw/`.

    python3 fetch_leetcode.py                # data/raw/*.parquet -> data/{train,test}.jsonl
    python3 build_arena.py --split train     # (and --split test) example input -> harness -> compile -> trace -> data/arena/train
    python3 ../autolabel.py --labels data/arena/train/stubs --cache data/arena/train/features --out data/arena/train/labels
