# CRIX — Code Runtime & Input eXplorer

**Find out why your answer fails**, and see it run step by step. For LeetCode functions, and for programs that read stdin (CSES, Codeforces, Project Euler), in C, C++, Python and Rust. Go is [experimental](#limits).

Give CRIX an answer with its example input and press **Why does it fail?** It looks for a small input on which the answer crashes, hangs or prints something wrong, and opens that run at the step where it goes wrong. It works offline, in your browser, Neovim or VS Code.

![CRIX stepping through a recursive maximum-depth answer: the tree, the running line and a sentence for each step](docs/demo.gif)

[Install](#install) · [Use](#use) · [Why does it fail?](#why-does-it-fail) · [Editors](#editors) · [Sandbox](#sandbox) · [Develop](#develop)

## Install

Three ways. Each one works by itself.

### VS Code

From a clone, `./install.sh --vscode` builds and installs both the program and the extension ([what the build needs](#from-source)). Or download the `.vsix` for your system from the [releases](https://github.com/ST3ALT4/crix/releases) and choose *Install from VSIX…* in the Extensions view. The program comes with it.

| System | File |
|---|---|
| Windows (runs in WSL; the extension helps you turn it on) | `crix-win32-x64.vsix` |
| Linux, or VS Code connected to WSL | `crix-linux-x64.vsix` |

### Release

On Linux x64 or in WSL2. For macOS and ARM, [build it](#from-source).

```bash
curl -fsSL https://raw.githubusercontent.com/ST3ALT4/crix/main/install.sh | bash
```

### From source

Install what the build needs, and [Bun](https://bun.sh), which builds the page:

| System | Command |
|---|---|
| Arch | `sudo pacman -S --needed clang lldb cmake pkgconf bubblewrap` |
| Ubuntu, Debian, WSL2 | `sudo apt-get install clang clangd lldb cmake pkg-config bubblewrap` (on Ubuntu 24.04 `lldb-20` instead of `lldb`) |
| Fedora | `sudo dnf install clang clang-tools-extra lldb cmake pkgconf bubblewrap` |
| macOS (experimental) | `xcode-select --install` and `brew install cmake pkgconf` |

Then:

```bash
git clone --depth 1 https://github.com/ST3ALT4/crix
cd crix
./install.sh --source
```

The libraries CRIX links (cppdap, jsoncpp, ONNX Runtime) are taken from your system, or downloaded if they are not there. To update, run `git pull` and `./install.sh --source` again. With `--vscode` instead of `--source`, it installs the VS Code extension too.

### After installing

The release and the source build both go into `~/.local/share/crix`, with a link in `~/.local/bin`. To remove CRIX, delete the folder and the link.

CRIX uses the compilers and debuggers of your system. `crix --doctor` shows which are missing and the command that installs them. C and C++ need clang; GCC can stay beside it, but the debugger misreads values in what GCC builds. Rust answers need lldb 20 or newer. The sandbox needs bubblewrap 0.8 or newer, which Ubuntu 22.04 does not have.

## Use

```bash
crix                                 # opens the page: paste the code there
crix examples/reverse_list.cpp       # opens it with this answer running
crix examples/two_sum.c --input="nums = [3,2,4], target = 6"
```

An answer file is the code as you would submit it. Its example input stands in a comment, `// input: nums = [2,7,11,15], target = 9` (`#` in Python), or comes from `--input`.

On the page, each argument has a box; paste a whole LeetCode test case into any of them to fill them all. `Ctrl+Enter` runs. Each step is told in a plain sentence, with the running line marked in your code. Click an underlined value to change it and run on from that step. The page saves nothing, so copy your code before you close it.

| Key | |
|---|---|
| `Space` | play |
| `L` / `J`, arrow keys | step forward / back |
| `R` or `Home`, `End` | first step, last step |
| `E` | key steps, or every line |
| `I` | the example input, when an editor is connected |

### Programs that read stdin

A file with its own `main` (in Python: code outside functions) runs as it is, without a harness. What it reads comes from `--stdin=<file>`, from the file `name.in` beside `name.cpp`, or from a comment:

```cpp
// stdin: 5 3
// 1 2
// 3 4
// 2 4
```

Global variables that the running function uses are shown too, large arrays only as far as they are in use. CRIX records at most 1000 steps, so use small inputs; for a Project Euler script, a smaller limit.

### Options

`crix --help` lists them all. The common ones:

| Option | |
|---|---|
| `--input=<text>`, `--stdin=<file>` | the example input of a function, of a program |
| `--check` | look for an input on which it crashes or does not end |
| `--reference=<file>` | the same, and compare with this slow answer |
| `--generator=<file>` | a program that makes the inputs |
| `--any-order` | the output may come in any order |
| `--max-steps=<N>` | steps to record, at most (default 1000) |
| `--serve` | print the page's address instead of opening it |
| `--doctor[=<language>]` | which tools are installed, and how to get the others |

Environment: `CRIX_MODEL_DIR` (model folder), `CRIX_UI_DIR` (folder of the built page), `CRIX_ADAPTER_MAX_MB` (memory limit of the debugger, default 3072).

## Why does it fail?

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

## Editors

**VS Code:** open an answer and click **Run in CRIX** or **Why does it fail?** above its `input:` comment. The [VS Code guide](editors/vscode/README.md) has the setup, how to lay out your files, keys, settings, Windows, and what to do if something does not work.

**Neovim:** add the plugin to your `init.lua`. It finds `build/crix` of the clone or the installed CRIX by itself.

```lua
vim.opt.rtp:append("/path/to/crix/editors/nvim")
```

| Command | |
|---|---|
| `:Crix` | run the buffer, unsaved changes included; again to refresh |
| `:CrixCheck` | why does it fail? Compares with `name_brute.py` (or `.cpp`, ...) if that is beside the file |
| `:CrixNext`, `:CrixPrev` | step |
| `:CrixStop` | close CRIX |

Options: `require("crix").setup({ cmd = "/path/to/crix", args = { "--max-steps=2000" }, open = function(url) ... end })`.

## Sandbox

An answer is code, and running it, or only compiling it, could do anything you can. So CRIX compiles, reads and runs answers in a sandbox: [bubblewrap](https://github.com/containers/bubblewrap) on Linux and in WSL2, `sandbox-exec` on macOS.

- **Your files:** out of sight, except the system folders, the compilers and the language servers, all read-only. An answer can only write to temporary folders that are thrown away.
- **Your environment variables:** not passed on.
- **Network:** none. On macOS, programs on your own computer (`localhost`) stay reachable, because the debuggers need that.
- **Other processes:** out of sight on Linux; on macOS visible, but it cannot stop or debug them.
- **Memory and number of processes:** limited on Linux where `systemd-run --user` works (else CRIX warns). On macOS only the memory of the debugger and its program is, and a program that detaches itself may go on after CRIX.

Where there can be no sandbox, CRIX refuses to run and says why. `--no-sandbox` runs answers with full access to your files and the network: only for code you trust. A tool in an unusual place, or a file the answer includes, can be shown with `--allow-read=<path>`.

The sandbox shares your system's kernel, so it does not protect against a bug in that.

## Limits

- One function per answer: class designs such as LRUCache and problems with a `Node` type are refused, with the reason.
- **Go is experimental:** its lists and trees are drawn only near the root, because the tracer does not follow Go pointers deeper yet.
- **macOS is experimental:** it builds from source, but its tests do not pass yet.
- A run is cut after 1000 steps (`--max-steps`), and stopped when one line takes more than 20 seconds. The page says so. A compiler gets 60 seconds.
- At most 256 values of an array or map are read.

## Develop

```bash
cmake -B build && cmake --build build -j4      # crix, the page and the tests
./build/crix examples/two_sum.c
ctest --test-dir build --output-on-failure -j4
```

For Python answers, this build finds `debugpy` in a `.venv` in this folder, in `~/.crix-python` or in the system's Python. One suite: `./build/crix-test --filter=harness_gen`; the page alone: `cd ui && bun test`. Tests whose compiler, debugger or language server is not installed are skipped.

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): how a run becomes a page, where the code is, the model and its training, releases
- [docs/PROTOCOL.md](docs/PROTOCOL.md): the messages between engine, page and editors

## License

CRIX is open source under the [Apache License 2.0](LICENSE). You may use, change and share it, also in products you sell. Whoever passes it on, changed or not, keeps the copyright and the [NOTICE](NOTICE) file, which credits ST3ALT4 as its author, and says what they changed.
