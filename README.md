# CRIX — Code Runtime & Input eXplorer

A multi-language visual code-execution and data-structure explorer that helps you **see how your code runs**, step by step.

Feed CRIX a source file (C, C++, Rust, Go) or a LeetCode-style function/class (C, C++, Python, Rust, Go). It combines **LSP symbol analysis**, **DAP step-by-step debugging**, and **name-free topology inference** to render an interactive **Vulkan + ImGui** visualization or output **headless JSON/table** traces.

---

## Modes

| Mode | Command | Description |
|------|---------|-------------|
| **Explorer** *(default GUI)* | `./build/crix <file>` | Interactive Vulkan + ImGui visualizer with code view, `Vars` / `Stack` / `Stdout` inspector, playback scrubber, and animated data-structure layouts. |
| **Arena** *(LeetCode-style GUI)* | `./build/crix --arena [file]` | Paste a function or `class Solution`, provide testcase JSON inputs, and step-visualize execution with an auto-generated harness. |
| **Headless** *(CLI / CI)* | `./build/crix --headless <file>` | Runs analysis and tracing without a window. Outputs a summary table, summary JSON (`--json`), or full step-by-step trace (`--out=<path.json>`). |

---

## How It Works

1. **Static Analysis (LSP):** Auto-detects the language server (`clangd`, `rust-analyzer`, `pyright`, `gopls`) to extract scopes, symbols, and types.
2. **Compilation / Harness:** Compiles source files with debug symbols, or wraps isolated Arena functions/classes with testcase inputs.
3. **Execution Tracing (DAP):** Steps through execution via `cppdap` + `lldb-dap`, capturing call stacks, scopes, stdout, and pointer/value mutations.
4. **Topology Inference:** Classifies data structures (lists, trees, graphs, arrays, stacks, queues, etc.) and variable roles from runtime pointer graphs and mutation behavior—without relying on variable or field names.
5. **Output:** Renders animated layouts in Vulkan/ImGui or exports structured JSON/tables in headless mode.

---

## Build

### Dependencies

- **Compiler & Toolchains:** `clang` / `clang++` (C++17), optional `rustc`, `go`, `python3`
- **LSP & DAP:** `clangd`, `lldb-dap`, `cppdap`, `jsoncpp` (optional: `rust-analyzer`, `pyright`, `gopls`)
- **Debug & LLVM:** `llvm` (`llvm-config`), `libdw` / `libelf` (`elfutils`)
- **Graphics & UI:** `vulkan` (`vulkan-headers`, `vulkan-icd-loader`), `sdl3`, `imgui`, `slangc` (or precompiled `.spv` in `shaders/`)
- **ML Sidecar:** Python 3 + `numpy` (`torch` for training)

### Compile

```bash
# Optional: initialize bundled submodules in external/ if not using system packages
git submodule update --init --recursive

cmake -B build -DCMAKE_CXX_COMPILER=clang++
cmake --build build -j$(nproc)
```

---

## Usage

```bash
./build/crix [--arena] [--headless] [--json] [--format=<table|json>]
             [--out=<path.json>] [--max-steps=<N>] [--adapter=<path>]
             [--lsp-server=<cmd>] [-v|--verbose] [-V|--version] [-h|--help]
             [file] [-- args...]
```

### Common Options

| Flag | Default | Description |
|------|---------|-------------|
| `--arena` | off | Start GUI in LeetCode-style `Arena` mode |
| `--headless` | off | Run without opening the GUI window |
| `--json` | off | Shorthand for `--headless --format=json` |
| `--format=<table\|json>` | `table` | Headless output format |
| `--out=<path.json>` | — | Export full step-by-step trace JSON |
| `--max-steps=<N>` | `1000` | Maximum DAP steps to record |
| `--adapter=<path>` | `lldb-dap` | Path to DAP adapter binary |
| `--lsp-server=<cmd>` | auto | Override auto-detected LSP server |
| `-v`, `--verbose` | off | Print LSP, DAP, and sidecar diagnostics |

---

## Examples

```bash
# Interactive visualizer (Explorer mode)
./build/crix tests/binary_tree.c

# LeetCode Arena mode
./build/crix --arena tests/lc_two_sum.c

# Headless summary table & JSON
./build/crix --headless tests/binary_tree.c
./build/crix --json tests/binary_tree.cpp

# Export full step-by-step trace
./build/crix --headless --out=/tmp/bt_trace.json tests/binary_tree.c
```

---

## Tests

Sample programs and Arena fixtures live in `tests/` and `tests/fixtures/`.

Run the `HarnessGenerator` unit test via CTest:

```bash
ctest --test-dir build --output-on-failure
```
