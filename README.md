# CRIX — Code Runtime & Input eXplorer

A multi-language visual code-execution and data-structure explorer built for **students and learners** to **see how code runs**, step by step.

Feed CRIX a source file (C, C++, Rust, Go) or a LeetCode-style function/class (C, C++, Python, Rust, Go). It combines **LSP symbol analysis**, **DAP step-by-step debugging**, and **name-free topology inference** to render an interactive **Vulkan + ImGui** visualization or output **headless JSON/table** traces.

> For a guided map of the codebase and data flow, see [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

---

## Modes

| Mode | Command | Description |
|------|---------|-------------|
| **Explorer** *(default GUI)* | `./build/crix <file>` | Clean Vulkan + ImGui visualizer with synchronized animations, textbook diagrams, code/vars inspector, Variables Island, and adaptive playback. |
| **Arena** *(LeetCode-style GUI)* | `Arena (LeetCode Mode)` tab in the GUI | Paste a function or `class Solution`, provide testcase JSON inputs, and step-visualize execution with an auto-generated harness. |
| **Headless** *(CLI / CI)* | `./build/crix --headless <file>` | Runs analysis and tracing without a window. Outputs a summary table, summary JSON (`--format=json`), or full step-by-step trace (`--out=<path.json>`). |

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

## Keyboard Shortcuts (Explorer)

| Shortcut | Action |
|----------|--------|
| `Space` | Play / Pause |
| `L` / `J` | Step Forward / Step Backward |
| `R` | Restart from step 1 |
| `F` | Fit & re-enable Auto-Fit camera |
| `I` | Toggle Inspector drawer (`Code` / `Vars` / `Stack` / `Stdout`) |
| `D` | Toggle comfortable / compact density |
| `Ctrl+O` / `Ctrl+S` | Open source file / Export trace JSON |
| `Ctrl+K` | Open Command Palette |

---

## How It Works

1. **Static Analysis (LSP):** Auto-detects the language server (`clangd`, `rust-analyzer`, `pyright`, `gopls`) to extract scopes, symbols, and types.
2. **Compilation / Harness:** Compiles source files with debug symbols, or wraps isolated Arena functions/classes with testcase inputs.
3. **Execution Tracing (DAP):** Steps through execution via `cppdap` + `lldb-dap`, capturing call stacks, scopes, stdout, pointer/value mutations, and optional `MidRunOverride` edits.
4. **Topology Inference:** Classifies data structures (lists, trees, graphs, arrays, stacks, queues, etc.) and variable roles from runtime pointer graphs and mutation behavior—without relying on variable or field names.
5. **Rendering:** Evaluates layouts in `AnimationEngine` and renders SDF nodes/edges via Vulkan (`shaders/*.slang`) + crisp text/UI via ImGui.

---

## Build

### Dependencies

- **Compiler & Toolchains:** `clang` / `clang++` (C++17), optional `rustc`, `go`, `python3`
- **LSP & DAP:** `clangd`, `lldb-dap`, `cppdap`, `jsoncpp` (optional: `rust-analyzer`, `pyright`, `gopls`)
- **Graphics & UI:** `vulkan` (`vulkan-headers`, `vulkan-icd-loader`), `sdl3`, `imgui`, `slangc` (shaders are compiled into `build/shaders/` at build time)
- **Model scripts (optional):** Python 3 with the deps in `pyproject.toml` (`torch`, `numpy`, `onnx`/`onnxscript`, `onnxruntime`); not needed at runtime — inference is built into the C++ binary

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
             [--lsp-server=<cmd>] [-v|--verbose] [-V|--version] [-h|--help]
             [file] [-- args...]
```

### Common Options

| Flag | Default | Description |
|------|---------|-------------|
| `--headless` | off | Run without opening the GUI window |
| `--format=<table\|json>` | `table` | Headless output format (`json` implies `--headless`) |
| `--out=<path.json>` | — | Export full step-by-step trace JSON |
| `--max-steps=<N>` | `1000` | Maximum DAP steps to record |
| `--adapter=<path>` | auto | Path to DAP adapter binary |
| `--lsp-server=<cmd>` | auto | Override auto-detected LSP server |
| `-v`, `--verbose` | off | Print LSP, DAP, and model diagnostics |

---

## Examples

```bash
# Interactive visualizer (Explorer mode; switch to the Arena tab for LeetCode-style snippets)
./build/crix examples/bubble_sort.c
./build/crix examples/binary_search.c
./build/crix examples/binary_tree.cpp

# Headless summary table & JSON
./build/crix --headless examples/binary_tree.c
./build/crix --format=json examples/binary_tree.cpp

# Export full step-by-step trace
./build/crix --headless --out=/tmp/bt_trace.json examples/binary_tree.c
```

---

## Tests

Sample programs live in `examples/`; Arena testcase fixtures live in `tests/fixtures/`.

Run the unit test binary (`harness_gen`, `topology_inferrer`, `compiler_and_trace`, and `anim_engine`) via CTest or directly:

```bash
ctest --test-dir build --output-on-failure
./build/crix-test
```

---

## Known Issues

- **Role classifier never emits `PRIMARY_ROOT` / `INDEX_CURSOR` from its explicit markers.** `classify_role_cpp()` in `src/runtime/topology_inferrer.cpp` looks for `is_root:1` / `is_cursor:1`, but `serialize_role_features()` never emits those tokens, so those branches are dead and roles fall through to the later heuristics. Tracked as a follow-up; fixing it will change primary-variable selection.
