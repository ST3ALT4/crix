# CRIX — Code Runtime & Input eXplorer

A multi-language visual code-execution and data-structure explorer that helps you **see how your code runs**, step by step.

Feed CRIX a source file (C, C++, Rust, Go) or a LeetCode-style function/class (C, C++, Python, Rust, Go) and it automatically runs **LSP static symbol analysis** alongside **DAP step-by-step debugging**, infers data-structure topologies without relying on variable or field names, and drives either an interactive **Vulkan + Slang + ImGui** visualization window or **headless JSON/table** debug output.

---

## Modes

CRIX runs a unified pipeline with **LSP and DAP enabled by default everywhere**:

| Mode | How to Launch | What You Get |
|------|---------------|--------------|
| **Explorer** *(default GUI)* | `./build/crix <file>` | End-to-end Vulkan + ImGui visualizer with in-UI `Explorer` ↔ `Arena` tab switching, synchronized code viewer, scoped `Vars` / `Stack` / `Stdout` inspector tabs, media dock scrubber, and animated DSA layouts. |
| **Arena** *(LeetCode-style GUI)* | `./build/crix --arena [file]` | Paste an isolated function or `class Solution`, enter or load testcase JSON inputs, auto-generate a compilable/debuggable wrapper via `HarnessGenerator`, and step-visualize execution. |
| **Headless** *(CLI / CI)* | `./build/crix --headless <file>` or `--json <file>` | Runs compilation, LSP, DAP tracing, and topology inference without opening a window. Outputs a summary table, summary JSON (with `topology_graph`), and/or full step-by-step trace JSON (`--out=<path.json>`). |

---

## How It Works

```
Input: Source file (Explorer / Headless) OR Function + Testcase JSON (Arena)
  │
  ├─► 1. Language Server Protocol (LSP) & LSIF Static Analysis
  │     Auto-detects server by extension (clangd, rust-analyzer, pyright, gopls)
  │     Queries textDocument/documentSymbol → extracts hierarchical scopes, kinds, types
  │
  ├─► 2. Compilation / Multi-Language Harness Generation
  │     • Explorer/Headless (compiler_helper): compiles C, C++, Rust, Go with debug symbols
  │       (clang/clang++ -g -O0, rustc -g, go build -gcflags="all=-N -l"), or loads ELF
  │     • Arena (HarnessGenerator): wraps isolated functions/classes with literal inputs
  │       across C, C++, Python, Rust, and Go
  │
  ├─► 3. Runtime Execution Tracing (DAP via cppdap + lldb-dap)
  │     Sets breakpoint at main(), single-steps through user code
  │     Captures call stack, scopes, stdout chunks, array/variable mutation deltas
  │     Dynamic pointer expansion (nodes_budget = 128 + visited_refs cycle guard)
  │     adapts to arbitrary data-structure depth instead of static depth cutoffs
  │
  ├─► 4. Zero-Name Behavioral Topology Inference
  │     • BehaviorAnalyzer: measures pointer graph in/out-degree, cycles, and mutation
  │       patterns (LIFO, FIFO, converging bounds) — completely invariant to identifier names
  │     • TopologyInferrer: queries fine-tuned CodeT5-small sidecar (model/infer.py) over
  │       stdin/stdout JSON to classify each variable's DSATopology
  │     • TopologyDetector: builds live node/edge graphs from runtime memory addresses and
  │       extracts real primitive payload values (zero-name field inspection)
  │
  └─► 5. Rendering & Debug Output
        • GUI: AnimEngine (incl. dynamic BFS/DFS hierarchical tree layout) + Vulkan/Slang
          shaders + ImGui inspector overlay
        • CLI: Summary table, summary JSON (--json, includes topology_graph nodes & edges),
          and full step-by-step trace export (--out=trace.json)
```

### Key Design Principles

- **Zero-Name Invariance:** Topology classification does not rely on hardcoded field or variable names like `left`, `right`, `next`, or `val`. Structure is inferred from self-referential pointer counts, live address graphs, and runtime mutation behavior.
- **Dynamic Structure Expansion:** Pointer chains are expanded dynamically using a node budget (`nodes_budget = 128`) and visited-reference cycle tracking (`visited_refs`), allowing multi-level trees, linked lists, and cyclic graphs to be captured cleanly.
- **General-Purpose Analysis:** CRIX treats every input as an arbitrary user program—no special-case overrides for specific test inputs.

---

## How the Topology Inference Model Works

Instead of brittle string heuristics (e.g., matching field names like `"next"`, `"left"`, `"right"`, or `"val"`), CRIX classifies data structures using a **fine-tuned `Salesforce/codet5-small` sequence-to-sequence model** operating on **name-free behavioral and structural tokens**.

### 1. Name-Free Feature Serialization (`TopologyInferrer::serialize_features`)

For each tracked variable at a given execution step, `BehaviorAnalyzer::analyze()` inspects the live DAP variable tree, pointer memory addresses, call stack, and mutation history, and `TopologyInferrer` serializes 11 invariant tokens (zero variable, field, or type names):

```text
kind:<PRIMITIVE|ARRAY|STRUCT|POINTER|OTHER> self_ref_fields:<N> ptr_out_deg:<N> ptr_in_deg:<N> has_cycle:<0|1> mut_pattern:<NONE|LIFO|FIFO|CONVERGING|STRIDED_2D|RANDOM> rec_depth:<N> array_dim:<N> field_count:<N> total_mutations:<N> total_elements:<N>
```

| Token | What It Captures |
|-------|------------------|
| `kind` | Value category (`POINTER`, `ARRAY`, `STRUCT`, `PRIMITIVE`, `OTHER`) |
| `self_ref_fields` | Number of self-referential pointer fields (e.g. `1` for a singly linked list node, `2` for a binary tree node) |
| `ptr_out_deg` / `ptr_in_deg` | Maximum out-degree and in-degree across the live pointer address graph |
| `has_cycle` | Whether a cycle exists in reachable heap/stack pointer addresses (`0` or `1`) |
| `mut_pattern` | Observed mutation access pattern across steps (`LIFO`, `FIFO`, `CONVERGING`, `STRIDED_2D`, `RANDOM`, `NONE`) |
| `rec_depth` | Active call-stack recursion depth |
| `array_dim` | Dimensionality of array/collection values (`1` for 1D sequence, `2` for 2D grid) |
| `field_count` | Number of fields inside a struct/class instance |
| `total_mutations` / `total_elements` | Observed mutation count and element count |

### 2. Model Architecture, Dataset & Output Classes

- **Model:** `Salesforce/codet5-small` (`AutoModelForSeq2SeqLM`), fine-tuned in `model/train.py` and saved to `model/fine_tuned/` (with optional ONNX export via `model/export_onnx.py`).
- **Training Data:** Generated and augmented in `model/data/` (`generate_dataset.py` + `augment.py` → `dataset.jsonl` / `dataset_aug.jsonl`) using purely structural/behavioral feature strings.
- **Classification Labels (11 classes):**
  `GENERIC_SCALAR`, `SEQUENCE_1D`, `GRID_2D`, `LINKED_LIST`, `BINARY_TREE`, `GENERAL_TREE`, `GENERAL_GRAPH`, `RECURSION_TREE`, `STACK`, `QUEUE`, `HASH_MAP`.

### 3. Long-Lived Sidecar IPC (`TopologyInferrer` ↔ `model/infer.py`)

1. `TopologyInferrer::init("model/infer.py")` forks a persistent Python child process (`.venv/bin/python` if present, otherwise `python3`) connected via `stdin`/`stdout` pipes.
2. `model/infer.py` loads `model/fine_tuned` onto CUDA (if available) or CPU once at startup.
3. For each inference query, C++ sends one JSON line:
   ```json
   {"input": "kind:POINTER self_ref_fields:2 ptr_out_deg:2 ptr_in_deg:1 has_cycle:0 mut_pattern:NONE rec_depth:3 array_dim:0 field_count:3 total_mutations:0 total_elements:0"}
   ```
4. The model tokenizes up to `128` input tokens, generates up to `8` output tokens, validates the predicted class against `VALID_LABELS`, and replies:
   ```json
   {"label": "BINARY_TREE"}
   ```
5. `TopologyDetector::buildGraph()` then uses the inferred `DSATopology` together with live memory addresses and zero-name primitive field inspection (`extract_binary_tree_recursive`) to build the visual node-edge graph.

---

## Build

### Dependencies

| Dependency | Purpose |
|------------|---------|
| `clang` / `clang++` | Host C++17 compiler (`Makefile`) & C/C++ debug target compilation |
| `rustc` / `go` / `python3` | Optional target toolchains for Rust, Go, and Python programs |
| `clangd` / `rust-analyzer` / `pyright` / `gopls` | Language servers (LSP) for symbol and scope extraction |
| `llvm` (`llvm-config`) | LLVM build flags |
| `libdw` / `libelf` | DWARF debug info (`elfutils`) |
| `cppdap` | Debug Adapter Protocol C++ client library |
| `jsoncpp` | JSON-RPC serialization for LSP |
| `lldb-dap` | DAP debugger backend |
| `vulkan` (`vulkan-headers`, `vulkan-icd-loader`) | Vulkan rendering backend |
| `sdl3` | Window management, input, and Vulkan surface creation |
| `slangc` (`/opt/slang/bin/slangc`) | Slang shader compiler targeting SPIR-V (or uses precompiled `.spv` in `shaders/`) |
| `imgui` | Graphical UI overlay (`Explorer` & `Arena` tabs, inspector drawers, media dock) |
| Python 3 + `torch` + `transformers` | Runs the fine-tuned CodeT5-small topology inference sidecar (`model/infer.py`) |

### Compile

```bash
make -j$(nproc)   # compiles shaders and builds ./build/crix
make clean        # removes ./build
```

---

## Usage

```bash
./build/crix [--arena] [--headless] [--json] [--format=<table|json>]
             [--out=<path.json>] [--max-steps=<N>] [--adapter=<path>]
             [--lsp-server=<cmd>] [file] [-- args...]
```

### Options

| Flag | Default | Description |
|------|---------|-------------|
| `--arena` | off | Start GUI in LeetCode-style `Arena` sub-mode |
| `--headless` | off | Run trace and export without launching the GUI window |
| `--json` | off | Shorthand for `--headless --format=json` (prints summary JSON with `topology_graph` to stdout) |
| `--format=<table\|json>` | `table` | Headless summary output format (`json` implies `--headless`) |
| `--out=<path.json>` | — | Export full step-by-step execution trace JSON to file |
| `--max-steps=<N>` | `1000` | Maximum DAP steps to record |
| `--adapter=<path>` | `lldb-dap` | Path to DAP adapter binary |
| `--lsp-server=<cmd>` | auto | Override auto-detected LSP server command |

### Language Server Auto-Detection

| File Extension | Default LSP Server |
|---|---|
| `.c`, `.cpp`, `.cc`, `.cxx`, `.h`, `.hpp` | `clangd` |
| `.rs` | `rust-analyzer` |
| `.py` | `pyright --stdio` |
| `.go` | `gopls` |
| Other | `clangd` (best-effort) |

---

## Examples

```bash
# Interactive Vulkan + ImGui Visualizer (Explorer mode)
./build/crix tests/binary_tree.c
./build/crix tests/bubble_sort.c
./build/crix tests/lc_two_sum.c

# Launch in LeetCode Arena mode
./build/crix --arena
./build/crix --arena tests/lc_two_sum.c

# Headless summary table
./build/crix --headless tests/binary_tree.c

# Headless summary JSON (includes inferred topology_graph nodes and edges)
./build/crix --json tests/binary_tree.cpp

# Headless full step-by-step trace export for debugging
./build/crix --headless --out=/tmp/bt_trace.json tests/binary_tree.c
```

---

## Test Programs & Fixtures

### Source Tests (`tests/`)

| File | Language | Exercises |
|------|----------|-----------|
| `tests/hello.c` | C | Globals, locals, function calls, conditionals, char arrays |
| `tests/bubble_sort.c` | C | Nested loops, array element swaps |
| `tests/quicksort.c` | C | Partitioning, recursion, array mutations |
| `tests/binary_search.c` | C | Converging index bounds |
| `tests/pointer_swap.c` | C | Pointer parameters, dereferencing |
| `tests/nested.c` | C | Recursion, typedefs, structs, enums, struct arrays |
| `tests/factorial.c` | C | Recursive call stack and return values |
| `tests/linked_list.c` / `tests/linked_list.cpp` | C / C++ | Dynamic singly linked list creation and traversal |
| `tests/binary_tree.c` / `tests/binary_tree.cpp` | C / C++ | Dynamic binary tree / BST insertion, depth, and traversal |
| `tests/binary_tree.rs` | Rust | Rust binary tree structure and traversal |
| `tests/binary_tree.go` | Go | Go binary tree structure and traversal |
| `tests/obfuscated_structures.c` | C | Single-letter fields (`v`, `z`, `k`, `p1`, `p2`) validating zero-name topology inference |
| `tests/lc_two_sum.c` | C | Combined LeetCode #1 (Two Sum) + #141 (Linked List Cycle) |

### Arena Fixtures & Unit Tests

- `tests/fixtures/arena_twosum.json` — LeetCode Two Sum testcase fixture
- `tests/fixtures/arena_binary_tree_cpp.json` — LeetCode C++ Binary Tree Arena fixture
- `tests/fixtures/arena_binary_tree_py.json` — LeetCode Python Binary Tree Arena fixture
- `tests/fixtures/bubble_sort_spec.json`, `tests/fixtures/linked_list_spec.json` — Track spec fixtures
- `tests/test_harness_gen.cpp` — Standalone unit test for multi-language `HarnessGenerator`:

```bash
clang++ -std=c++17 -I./include -I./include/common -I./include/runtime \
  src/runtime/harness_generator.cpp tests/test_harness_gen.cpp \
  -o build/test_harness_gen && ./build/test_harness_gen
```
