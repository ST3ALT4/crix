# CRIX — Code Runtime & Input eXplorer

**See how your LeetCode answer runs**, step by step.

Paste an answer (C, C++, Python, Rust or Go) and its example input. CRIX combines a **live language-server program graph**, **DAP step-by-step debugging**, and a **learned render-plan model** to render an interactive **Vulkan + ImGui** visualization or output **headless JSON/table** traces.

> For a guided map of the codebase and data flow, see [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

---

## Modes

| Mode | Command | Description |
|------|---------|-------------|
| **Window** | `./build/crix [answer]` | **Answer** tab: paste a function or `class Solution` with its example input and press Run. **Visualizer** tab: the animated diagrams, code/vars inspector, Variables Island and adaptive playback. |
| **Browser** *(new)* | `./build/crix --serve <answer>` | Prints a localhost address with the step-by-step page. |
| **Neovim** *(new)* | `:Crix` | Sends the current buffer to that page and highlights the running line. See [Neovim](#neovim). |
| **Headless** *(CLI / CI)* | `./build/crix --headless <answer>` | Traces the answer without a window. Outputs a summary table, summary JSON (`--format=json`), or full step-by-step trace (`--out=<path.json>`). |

---

## Key Visualizer Features

- **Synchronized Animation Engine**: Nodes, edges, pointer pills, and labels interpolate in lockstep using matching `smoothstep` easing, with scale-in for new nodes and tip-growth for new edges.
- **Explicit Comparisons & Swap Detection**: Displays what is being compared (`Compare arr[0] (5) > [1] (3)`, `Compare arr[mid] (7) < target (9)`) on both the canvas and comparison arcs, `"was <prev>"` mutation diffs, and curved `"swap"` arcs.
- **Textbook-Quality Diagrams**:
  - **Trees**: Non-overlapping subtree-width layout with circular SDF nodes, perimeter-clipped edges, and `L`/`R` branch tags.
  - **Linked Lists**: Two-compartment `[data | next]` nodes with explicit `NULL` tail terminators for acyclic lists and cycle arches for cyclic lists.
  - **Arrays & Windows**: Hollow `[low..high]` active-window brackets, proportional value bars, and index pointers.
  - **Stacks & Queues**: U-shaped open-top stack containers and horizontal queue channel rails.
- **Adaptive Pedagogical Pacing (`Adaptive:On`)**: Automatically slows down on critical events (`Slow-Mo: Swap`, `Slow-Mo: Mutation`, `Slow-Mo: Call`) with a settle/hold phase, and speeds through boilerplate steps.
- **Scope Continuity**: Shows `"-> Entered func()"` / `"<- Returned to func()"` banners on function calls and keeps the primary data structure visible across helper calls via caller-frame lookup.
- **Variables Island & Mid-Run Editing**: Displays secondary active-scope variables in a floating corner island; click any primitive variable to edit its value mid-run (`Apply`) and re-trace from that step via DAP.

---

## Neovim

Add the plugin to your `init.lua` (it finds `build/crix` by itself):

```lua
vim.opt.rtp:append("/path/to/crix/editors/nvim")
```

Open an answer with an example input in a comment, `// input: nums = [2,7,11,15], target = 9` (`#` in Python), and run `:Crix`. Unsaved changes are included. Running it again refreshes the same tab.

`:CrixNext` and `:CrixPrev` step without leaving Neovim; `:CrixStop` closes CRIX. Options: `require("crix").setup({ cmd = "/path/to/crix", args = { "--max-steps=2000" } })`.

The page tells each step in a plain sentence, with the calculation and the line of code behind it. It stops at the steps that matter; "Every line" stops at each line. In a recursive tree answer, every node shows whether it is not visited, waiting, current or done, and the answer it gave. Neighbour lists that the code walks from node to node are drawn as a graph, with a button to see the table. A long condition lists each part with a tick or a cross. Neovim shows the sentence next to the line.

Click an underlined value, or a cell of an array or grid, to change it and run on from that step; "Your changes" lists the edits, with Undo. **Input** tries another example input. Neither touches your file.

In the page: `Space` plays, `L`/`J` or the arrow keys step, `R` restarts, `E` switches between key steps and every line, `C` shows the code, `I` opens the example input.

---

## Keyboard Shortcuts

| Shortcut | Action |
|----------|--------|
| `Ctrl+Enter` | Run (Answer tab) |
| `E` | Edit the answer |
| `Space` | Play / Pause |
| `L` / `J` | Step Forward / Step Backward |
| `R` | Restart from step 1 |
| `F` | Fit & re-enable Auto-Fit camera |
| `I` | Toggle Inspector drawer (`Code` / `Vars` / `Stack` / `Stdout`) |
| `D` | Toggle comfortable / compact density |
| `Ctrl+O` / `Ctrl+S` | Open answer / Export trace JSON |
| `Ctrl+K` | Open Command Palette |

---

## How It Works

1. **Harness:** Wraps the answer in a small program that builds the example input (arrays, linked lists, trees) and calls the function whose parameters match it.
2. **Program graph (LSP):** Auto-detects the language server (`clangd`, `rust-analyzer`, `pyright`, `gopls`) and records every symbol, its declared type and all its occurrences.
3. **Execution Tracing (DAP):** Steps through execution via `cppdap` + `lldb-dap`, capturing call stacks, scopes, stdout, pointer/value mutations, and optional `MidRunOverride` edits. Only the answer's own steps are shown, not the harness's.
4. **Render plan:** A small ONNX model reads the program graph and each step's values and facts — never variable names — and decides what to draw: which variables are structures and in which layout (array, grid, list, tree, heap, graph, stack, queue, map), which are cursors, range bounds or node pointers into them, which are watched, and which are hidden. No model, no run: there is no rule-based fallback.
5. **Rendering:** Evaluates layouts in `AnimationEngine` and renders SDF nodes/edges via Vulkan (`shaders/*.slang`) + crisp text/UI via ImGui.

---

## Build

### Dependencies

- **Compiler & Toolchains:** `clang` / `clang++` (C++17), optional `rustc`, `go`, `python3`
- **LSP & DAP:** `clangd`, `lldb-dap`, `cppdap`, `jsoncpp` (optional: `rust-analyzer`, `pyright`, `gopls`)
- **Graphics & UI:** `vulkan` (`vulkan-headers`, `vulkan-icd-loader`), `sdl3`, `imgui`, `slangc` (shaders are compiled into `build/shaders/` at build time)
- **Web page:** `bun` (builds `ui/` as part of the normal build; without it `--serve` has no page)
- **Render-plan model runtime (required):** `onnxruntime` (C/C++ library); the model (`plan.json`, `function.onnx` and, for Trace-BERT, `program.onnx`) is looked up in `$CRIX_MODEL_DIR`, `<exe>/../models/plan`, then `./models/plan`
- **Model scripts (optional):** Python 3 with the deps in `pyproject.toml` (`torch`, `numpy`, `onnx`/`onnxscript`, `onnxruntime`), only needed to train or export models

### Compile

```bash
# Optional: vendor imgui/SDL/cppdap/jsoncpp in external/ (see external/README.md)

cmake -B build -DCMAKE_CXX_COMPILER=clang++
cmake --build build -j$(nproc)
```

---

## Usage

```bash
./build/crix [--headless] [--format=<table|json>]
             [--out=<path.json>] [--max-steps=<N>] [--adapter=<path>]
             [--lsp-server=<cmd>] [--model=<dir>] [-v|--verbose] [-V|--version] [-h|--help]
             [--input=<text>] [--function=<name>]
             [answer]
```

### Common Options

| Flag | Default | Description |
|------|---------|-------------|
| `--input=<text>` | the file's | Example input as on LeetCode: `"nums = [2,7,11,15], target = 9"` |
| `--function=<name>` | matched | Function to call (default: the one whose parameters match the input) |
| `--serve` | off | Show the answer in the browser, on localhost |
| `--stdio` | off | JSON messages on stdin/stdout, for editors ([docs/PROTOCOL.md](docs/PROTOCOL.md)) |
| `--headless` | off | Run without opening the GUI window |
| `--format=<table\|json>` | `table` | Headless output format (`json` implies `--headless`) |
| `--out=<path.json>` | — | Export full step-by-step trace JSON |
| `--max-steps=<N>` | `1000` | Maximum DAP steps to record |
| `--adapter=<path>` | auto | Path to DAP adapter binary |
| `--lsp-server=<cmd>` | auto | Override auto-detected LSP server |
| `--model=<dir>` | auto | Render-plan model directory (runs are refused without a model) |
| `-v`, `--verbose` | off | Print LSP, DAP, and model diagnostics |

Environment: `CRIX_MODEL_DIR` (model directory), `CRIX_ADAPTER_MAX_MB` (default 3072: a trace stops if the debug adapter uses more memory than this; debug adapters and language servers are also killed when crix exits).

---

## Examples

An answer file is the code as you would submit it. Its input may stand in a comment line, `// input: ...` (`# input: ...` in Python); `--input` replaces it. A testcase JSON (`language`, `code`, `example`, optional `function_name`) works too.

```bash
./build/crix                                   # start with Two Sum in the editor
./build/crix examples/reverse_list.cpp
./build/crix examples/two_sum.c --input="nums = [3,2,4], target = 6"

# Headless summary table & JSON
./build/crix --headless examples/max_depth.py
./build/crix --format=json examples/unique_paths.cpp

# Export full step-by-step trace
./build/crix --headless --out=/tmp/trace.json examples/invert_tree.go
```

---

## Tests

Run the unit test binary (`harness_gen`, `compiler_and_trace`, `anim_engine`, `fact_extractor`, `program_graph`, `plan_model`, `tracing`) via CTest or directly:

```bash
ctest --test-dir build --output-on-failure
./build/crix-test
```

---
