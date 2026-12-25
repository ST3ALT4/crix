# CRIX — Code Runtime & Input eXplorer

**See how your LeetCode answer runs**, step by step.

Give it an answer (C, C++, Python, Rust or Go) with its example input. CRIX combines a **live language-server program graph**, **DAP step-by-step debugging**, and a **learned render-plan model** to explain the run on an offline **web page**, where you paste the code or which you open from the command line, Neovim or VS Code.

![CRIX stepping through a recursive maximum-depth answer: the tree, the running line and a sentence for each step](docs/demo.gif)

> For a guided map of the codebase and data flow, see [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

---

## Modes

| Mode | Command | Description |
|------|---------|-------------|
| **Browser** | `./build/crix` | Opens the page: paste an answer, give it an example input and press **Run**. `./build/crix <answer>` opens it with that file loaded and running. The page is served on localhost only; `--serve` prints the address instead of opening it. |
| **Neovim** | `:Crix` | Sends the current buffer to that page and highlights the running line. See [Neovim](#neovim). |
| **VS Code** | *CRIX: Run This Answer Step by Step* | Shows the page in a tab beside the code and highlights the running line. See [VS Code](#vs-code). |

---

## The Page

Your code and its test case are on the left, the run on the right; drag the line between them to change their widths. Paste your answer; the language is guessed from the code and can be changed in the list, as can the function when there are several. The test case has a box for each argument. Paste a whole one from LeetCode into any box, one value per line or as `nums = [2,7,11,15], target = 9`, and it fills them all; an `// input: ...` comment in the code fills them too. Press **Run** (`Ctrl+Enter`, or `Enter` in a box). The line that runs is marked in your code. After a change, the run fades until you press Run again. If the code does not compile, the error is shown and your code stays. Nothing is saved: copy your code before you close CRIX. When Neovim or VS Code is connected, the code stays there and the page shows only the run.

The page tells each step in a plain sentence, with the calculation and the line of code behind it. It stops at the steps that matter; "Every line" stops at each line. With more than two structures, those that the current lines do not use shrink to one line; click one to draw it. In a recursive tree answer, every node shows whether it is not visited, waiting, current or done, and the answer it gave. Neighbour lists that the code walks from node to node are drawn as a graph, with a button to see the table. A long condition lists each part with a tick or a cross. Neovim and VS Code show the sentence next to the line.

Click an underlined value, or a cell of an array or grid, to change it and run on from that step; "Your changes" lists the edits, with Undo. With an editor connected, **Input** tries another example input. Neither touches your file.

Keys: `Space` plays, `L`/`J` or the arrow keys step, `R` or `Home` goes to the start and `End` to the end, `E` switches between key steps and every line, `I` opens the example input when an editor is connected. While you type in the code or a box, the keys belong to that.

---

## Neovim

Add the plugin to your `init.lua` (it finds `build/crix` by itself):

```lua
vim.opt.rtp:append("/path/to/crix/editors/nvim")
```

Open an answer with an example input in a comment, `// input: nums = [2,7,11,15], target = 9` (`#` in Python), and run `:Crix`. Unsaved changes are included. Running it again refreshes the same tab.

`:CrixNext` and `:CrixPrev` step without leaving Neovim; `:CrixStop` closes CRIX. Options: `require("crix").setup({ cmd = "/path/to/crix", args = { "--max-steps=2000" } })`, and `open = function(url) ... end` to open the page in your own way.

---

## VS Code

Package the extension and install it (needs `bun`):

```bash
cd editors/vscode && bun run package
code --install-extension crix.vsix
```

Set `crix.path` in the settings to `/path/to/crix/build/crix`, unless `crix` is on your PATH. Then open an answer and click **Run in CRIX** above its `input:` comment, press the CRIX button at the top right of the editor, or `Ctrl+Alt+X` (`Cmd+Alt+X`). Without such a comment, CRIX asks for an example input. Unsaved changes are included.

The running line is marked in the code with its sentence, hovering over a variable shows its value at that step, and compiler errors and crashes are underlined. The status bar shows where CRIX is; after a change, click it to run the new code. `Ctrl+Alt+.` and `Ctrl+Alt+,` step. Closing the tab stops CRIX. Settings: `crix.arguments`, `crix.runOnSave`, `crix.codeLens`, `crix.wslDistribution`.

Tests in a real VS Code: `code --extensionDevelopmentPath=$PWD/editors/vscode --extensionTestsPath=$PWD/editors/vscode/test/index.js`

---

## How It Works

1. **Harness:** Wraps the answer in a small program that builds the example input (arrays, linked lists, trees) and calls the function whose parameters match it.
2. **Program graph (LSP):** Auto-detects the language server (`clangd`, `rust-analyzer`) for C, C++ and Rust and records every function and variable; the tracer uses it to leave out variables that have no value yet.
3. **Execution Tracing (DAP):** Steps through execution via `cppdap` + `lldb-dap`, capturing call stacks, scopes, stdout, pointer/value mutations, and optional `MidRunOverride` edits. Only the answer's own steps are shown, not the harness's.
4. **Render plan:** A small graph neural network (ONNX) reads each step's values, types and facts — never the code or a name — and decides what to draw: which variables are structures and in which layout (array, grid, list, tree, heap, graph, stack, queue, map), which are cursors, range bounds or node pointers into them, which are watched, and which are hidden. No model, no run: there is no rule-based fallback.
5. **Page:** `ui/` (Svelte, SVG) turns the steps into sentences and drawings.

---

## Sandbox

An answer is code, and running it, or only compiling it, could do anything you can. So CRIX compiles, reads and runs answers in a sandbox: [bubblewrap](https://github.com/containers/bubblewrap) on Linux and in WSL2, `sandbox-exec` on macOS.

- **Your files:** out of sight, except the system folders, the compilers and the language servers, all read-only. An answer can only write to temporary folders that are thrown away.
- **Your environment variables:** not passed on.
- **Network:** none. On macOS, programs on your own computer (`localhost`) stay reachable, because the debuggers need that.
- **Other processes:** out of sight on Linux; on macOS visible, but it cannot stop or debug them.
- **Memory and number of processes:** limited on Linux where `systemd-run --user` works (else CRIX warns). On macOS only the memory of the debugger and its program is, and a program that detaches itself may go on after CRIX.

Where there can be no sandbox, CRIX refuses to run and says why. `--no-sandbox` runs answers with full access to your files and the network: only for code you trust. A tool in an unusual place, or a file the answer includes, can be shown with `--allow-read=<path>`.

The sandbox shares your system's kernel, so it does not protect against a bug in that. `crix-features`, the tool that traces training data, does not use it.

---

## Build

### Systems

- **Linux:** as below. On Ubuntu 24.04 install `lldb-20` and link its debugger to the usual name: `sudo ln -s /usr/bin/lldb-dap-20 /usr/local/bin/lldb-dap`.
- **macOS:** `brew install jsoncpp onnxruntime pkgconf cmake`, cppdap in `external/` (see [external/README.md](external/README.md)), and Xcode or its command line tools, which have `clang` and `lldb-dap`. Not tested on a Mac yet.
- **Windows:** in WSL2, as on Linux. Install it with `wsl --install`. The page opens in the Windows browser, and the VS Code extension on Windows finds `crix` in WSL.

### Dependencies

- **Build:** `cmake` 3.20 or newer, `pkg-config`
- **Sandbox:** on Linux `bwrap` (bubblewrap 0.8 or newer), and `systemd-run` for the limits; macOS has its own
- **Compiler & Toolchains:** `clang` / `clang++` (C++17), optional `rustc`, `go`, `python3`
- **LSP & DAP:** `clangd`, `lldb-dap` (LLVM 20 or newer for Rust answers; 18 is enough for C and C++), `cppdap`, `jsoncpp` (optional: `rust-analyzer` for Rust, `dlv` for Go)
- **Python answers:** `debugpy`, which may be in a `.venv` in this folder (`python3 -m venv .venv && .venv/bin/pip install debugpy`)
- **Web page:** `bun` (builds `ui/` as part of the normal build; without it only `--stdio` works)
- **Render-plan model runtime (required):** `onnxruntime` (C/C++ library); the model (`plan.json`, `function.onnx`) is looked up in `$CRIX_MODEL_DIR`, else `<exe>/../models/plan`
- **Model scripts (optional):** Python 3.14 or newer with the deps in `pyproject.toml` (`torch`, `numpy`, `onnx`, `onnxruntime`, `pyarrow`), only needed to train or export models

### Compile

```bash
# Optional: vendor cppdap/jsoncpp in external/ (see external/README.md)

cmake -B build -DCMAKE_CXX_COMPILER=clang++
cmake --build build -j$(nproc)
```

---

## Usage

```bash
./build/crix [--serve] [--stdio] [--max-steps=<N>] [--adapter=<path>]
             [--lsp-server=<cmd>] [--model=<dir>] [-v|--verbose] [-V|--version] [-h|--help]
             [--input=<text>] [--function=<name>] [--allow-read=<path>] [--no-sandbox]
             [answer]
```

### Common Options

| Flag | Default | Description |
|------|---------|-------------|
| `--input=<text>` | the file's | Example input as on LeetCode: `"nums = [2,7,11,15], target = 9"` |
| `--function=<name>` | matched | Function to call (default: the one whose parameters match the input) |
| `--serve` | off | Print the page's address instead of opening it |
| `--stdio` | off | JSON messages on stdin/stdout, for editors ([docs/PROTOCOL.md](docs/PROTOCOL.md)) |
| `--max-steps=<N>` | `1000` | Maximum DAP steps to record |
| `--adapter=<path>` | auto | Path to DAP adapter binary |
| `--lsp-server=<cmd>` | auto | Override auto-detected LSP server |
| `--model=<dir>` | auto | Render-plan model directory (runs are refused without a model) |
| `--allow-read=<path>` | — | Show the [sandbox](#sandbox) another file or folder, read-only; may be repeated |
| `--no-sandbox` | off | Run answers with access to all your files and the network |
| `-v`, `--verbose` | off | Print LSP, DAP, and model diagnostics |

Environment: `CRIX_MODEL_DIR` (model directory), `CRIX_UI_DIR` (folder of the built page, default `<exe>/../ui/dist`), `CRIX_ADAPTER_MAX_MB` (default 3072: a trace stops if the debug adapter uses more memory than this, and the whole sandbox gets 1024 more; debug adapters and language servers are also killed when crix exits).

---

## Examples

An answer file is the code as you would submit it. Its input may stand in a comment line, `// input: ...` (`# input: ...` in Python); `--input` replaces it. A testcase JSON (`language`, `code`, `example`, optional `function_name`) works too.

```bash
./build/crix                            # paste the code in the page
./build/crix examples/reverse_list.cpp
./build/crix examples/two_sum.c --input="nums = [3,2,4], target = 6"
```

---

## Limits

- One function per answer: class designs such as LRUCache and problems with a `Node` type are refused, with the reason.
- Go lists and trees are drawn only near the root: the tracer does not follow Go pointers deeper yet.
- A run is cut after 1000 steps (`--max-steps`), and stopped when one line takes more than 20 seconds. The page says so. A compiler gets 60 seconds.
- At most 256 values of an array or map are read.

---

## Tests

```bash
ctest --test-dir build --output-on-failure -j4   # everything: C++ suites, the page, the Neovim plugin
./build/crix-test --filter=harness_gen           # one C++ suite
cd ui && bun test                                # the page alone
```

The suites are `common`, `harness_gen`, `compiler_and_trace`, `visual_scene`, `fact_extractor`, `program_graph`, `plan_model`, `tracing`, `structure_graph`, `server`, `app` (the built `crix`, driven as an editor and as the page do) and `answers` (answers whose result, crash or refusal is known). Cases whose compiler, debugger or language server is not installed are skipped.
