# CRIX — Code Runtime & Input eXplorer

**Find out why your answer fails**, and see it run step by step. For LeetCode functions, and for programs that read stdin: CSES, Codeforces, Project Euler.

Give it an answer (C, C++, Python, Rust or Go) with its example input. Press **Why does it fail?** and CRIX looks for a small input on which it crashes, hangs or prints something wrong, and opens that run at the step where it goes wrong. CRIX combines a **live language-server program graph**, **DAP step-by-step debugging**, and a **learned render-plan model** to explain the run on an offline **web page**, where you paste the code or which you open from the command line, Neovim or VS Code.

![CRIX stepping through a recursive maximum-depth answer: the tree, the running line and a sentence for each step](docs/demo.gif)

> For a guided map of the codebase and data flow, see [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

---

## Install

**VS Code:** install the CRIX extension; its program comes with it. Open an answer and click **Run in CRIX**. If a compiler or debugger for your language is missing, CRIX names it and shows how to install it, step by step, or does that for you. On Windows it helps you turn on WSL, where it runs. See [VS Code](#vs-code).

**Without VS Code**, on Linux, in WSL2 and on macOS (x64, arm64):

```bash
curl -fsSL https://raw.githubusercontent.com/ST3ALT4/crix/main/install.sh | bash
```

It goes into `~/.local/share/crix`, and nothing outside your home folder changes. The compilers and debuggers come from your system: `crix --doctor` shows which are there and the command that installs the others. CRIX does not bring compilers. For C and C++ that is clang; GCC can stay beside it, but is not used: the debugger misreads values in what GCC builds.

---

## Why Does It Fail?

| What you give | What CRIX finds |
|---|---|
| the answer and its example | crashes, endless loops, reads past the end of a list, integer overflow |
| and a slow answer that is surely right, in any of the languages | wrong outputs too |
| or the expected output, in a comment `// output: [0,1]` | whether the example itself comes out right |

CRIX makes hundreds of inputs shaped like your example: as many numbers as `n` says, vertices between 1 and `n`, trees that are trees, grids with one start and one end. It runs them without a debugger, small ones first, keeps the smallest that fails, and shows next to it a similar one that works.

- It knows the problem's limits only from your example. An input that is less regular than that (unsorted, repeated or larger values) is marked, and **This input is not allowed** searches on without such inputs.
- Where several outputs are right, tick *The output may come in any order*. A problem that accepts any valid answer in another sense cannot be compared.
- For an input whose shape CRIX cannot work out, give a generator: a program that reads `seed size` and prints an input.
- For a wrong output, CRIX follows the value back through the run: the line that printed it, the lines that made the values it is built from, and the constants they began with. Each line of that list is a fact of the run, with its calculation, and a click opens its step in the drawing. No language model is asked. CRIX does not know what you meant, so it cannot say which of these lines is the mistake; where it does not understand a line, it leaves it out.
- No failing input found is no proof that there is none: time limits and very large inputs are not tried.

```bash
crix max_subarray.cpp --reference=max_subarray_brute.py
crix max_subarray.cpp --check                              # only crashes and endless loops
```

Try it with [examples/programs](examples/programs).

---

## Programs That Read stdin

A file with its own `main` (in Python: code outside functions) runs as it is, without a harness. What it reads comes from `--stdin=<file>`, from the file `name.in` beside `name.cpp`, or from a comment:

```cpp
// stdin: 5 3
// 1 2
// 3 4
// 2 4
```

Global variables that the running function uses are shown too, large arrays only as far as they are in use. CRIX records at most 1000 steps, so use small inputs; for a Project Euler script, a smaller limit.

---

## Modes

| Mode | Command | Description |
|------|---------|-------------|
| **Browser** | `./build/crix` | Opens the page: paste an answer, give it an example input and press **Run**. `./build/crix <answer>` opens it with that file loaded and running. The page is served on localhost only; `--serve` prints the address instead of opening it. |
| **Neovim** | `:Crix`, `:CrixCheck` | Sends the current buffer to that page and highlights the running line. See [Neovim](#neovim). |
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

`:CrixCheck` looks for an input on which it fails, and compares with `name_brute.py` (or `.cpp`, ...) if that is beside the file.

`:CrixNext` and `:CrixPrev` step without leaving Neovim; `:CrixStop` closes CRIX. Options: `require("crix").setup({ cmd = "/path/to/crix", args = { "--max-steps=2000" } })`, and `open = function(url) ... end` to open the page in your own way.

---

## VS Code

Get the `.vsix` for your system from the [releases](https://github.com/ST3ALT4/crix/releases) and choose *Install from VSIX…* in the Extensions view:

| System | File |
|---|---|
| Windows | `crix-win32-x64.vsix` |
| Mac (Apple chip / Intel) | `crix-darwin-arm64.vsix` / `crix-darwin-x64.vsix` |
| Linux, or VS Code connected to WSL | `crix-linux-x64.vsix` |

From this repository: `scripts/package.sh`, then `scripts/package_extension.sh linux-x64`. The extension alone, which downloads the program when you first run it: `cd editors/vscode && bun run package`.

*CRIX: Set Up a Language* checks what is there and says what is missing. To use your own build, set `crix.path` to `/path/to/crix/build/crix`. Then open an answer and click **Run in CRIX** above its `input:` comment, press the CRIX button at the top right of the editor, or `Ctrl+Alt+X` (`Cmd+Alt+X`). Without such a comment, CRIX asks for an example input. Unsaved changes are included.

**Why does it fail?** stands beside it (`Ctrl+Alt+W`, `Cmd+Alt+W`). A slow answer called `name_brute.py` or `brute.cpp` in the same folder is used by itself, as is a generator `name_gen.py` or `gen.py`; otherwise CRIX asks once. A program's input comes from `name.in`, which CRIX offers to create.

The running line is marked in the code with its sentence, hovering over a variable shows its value at that step, and compiler errors and crashes are underlined. The status bar shows where CRIX is; after a change, click it to run the new code. `Ctrl+Alt+.` and `Ctrl+Alt+,` step. Closing the tab stops CRIX. Settings: `crix.arguments`, `crix.runOnSave`, `crix.codeLens`, `crix.wslDistribution`.

Tests in a real VS Code: `code --extensionDevelopmentPath=$PWD/editors/vscode --extensionTestsPath=$PWD/editors/vscode/test/index.js`

---

## How It Works

0. **Search:** For *Why does it fail?*, runs the answer on many inputs (C and C++ with clang's address and undefined-behaviour sanitizers) and goes on with the one that fails.
1. **Harness:** Leaves a program as it is. Wraps a function in a small program that builds the example input (arrays, linked lists, trees) and calls the function whose parameters match it.
2. **Program graph (LSP):** Auto-detects the language server (`clangd`, `rust-analyzer`) for C, C++ and Rust and records every function and variable; the tracer uses it to leave out variables that have no value yet.
3. **Execution Tracing (DAP):** Steps through execution via `cppdap` + `lldb-dap`, capturing call stacks, scopes, stdout, pointer/value mutations, and optional `MidRunOverride` edits. Only the answer's own steps are shown, not the harness's.
4. **Render plan:** A small graph neural network (ONNX) reads each step's values, types and facts — never the code or a name — and decides what to draw: which variables are structures and in which layout (array, grid, list, tree, heap, graph, stack, queue, map), which are cursors, range bounds or node pointers into them, which are watched, and which are hidden. Only where the type leaves no doubt (a `std::map`, a node with a list of children) is its layout corrected. No model, no run: there is no rule-based fallback.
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

- **Linux:** as below. On Ubuntu 24.04 install `lldb-20`; CRIX finds it in `/usr/lib/llvm-20/bin` by itself. `build/crix --doctor` shows what is missing.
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
             [--input=<text>] [--stdin=<file>] [--function=<name>] [--doctor]
             [--check] [--reference=<file>] [--generator=<file>] [--any-order]
             [--allow-read=<path>] [--no-sandbox]
             [answer]
```

### Common Options

| Flag | Default | Description |
|------|---------|-------------|
| `--input=<text>` | the file's | Example input as on LeetCode: `"nums = [2,7,11,15], target = 9"` |
| `--stdin=<file>` | the file's | What a program reads |
| `--check` | off | Look for an input on which it crashes or does not end |
| `--reference=<file>` | none | The same, and compare with this slow answer |
| `--generator=<file>` | none | Makes the inputs: reads `seed size`, prints one |
| `--any-order` | off | The output may come in any order |
| `--doctor[=<language>]` | | Which tools are installed, and how to get the others |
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

---

## License

CRIX is open source under the [Apache License 2.0](LICENSE). You may use, change and share it, also in products you sell. Whoever passes it on, changed or not, keeps the copyright and the [NOTICE](NOTICE) file, which credits ST3ALT4 as its author, and says what they changed.
