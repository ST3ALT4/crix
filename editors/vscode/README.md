# CRIX

Why does your answer fail? CRIX finds a small input that breaks it, and shows the run step by step: its arrays, lists, trees and graphs, with a plain sentence for each step. For C, C++, Python and Rust; Go is experimental. Everything runs on your computer, in a sandbox.

It works with LeetCode functions and with programs that read stdin (CSES, Codeforces, Project Euler).

CRIX uses the compilers and debuggers of your computer. If one is missing for your language, it names it and shows how to install it, step by step, or does that for you if you like. *CRIX: Set Up a Language* checks at any time.

![CRIX stepping through an answer](https://raw.githubusercontent.com/ST3ALT4/crix/main/docs/demo.gif)

New here? *CRIX: Open an Example with a Bug* gives you one to try.

Your code is not sent anywhere, and CRIX collects no usage data. Only installing uses the network.

## Install

**A release:** download the `.vsix` for your system (Windows x64, or Linux x64) from the [releases](https://github.com/ST3ALT4/crix/releases), and choose *Install from VSIX…* in the `…` menu of the Extensions view. The program comes with it.

**From source,** on Linux, in WSL and on macOS (experimental), after [installing what the build needs](https://github.com/ST3ALT4/crix#from-source):

```bash
git clone --depth 1 https://github.com/ST3ALT4/crix
cd crix
./install.sh --vscode
```

This builds CRIX, installs it in your home folder, and packs and installs the extension. Then reload the VS Code windows that are open (*Developer: Reload Window*).

- It looks for `code`, `code-insiders`, `codium` and `cursor`, and takes the first. To choose: `CRIX_CODE=codium ./install.sh --vscode`.
- If it finds none, it says where the packed `crix.vsix` is, for *Install from VSIX…*.

Update with `git pull` and the same command. To remove the extension, uninstall it in the Extensions view; to remove the program, delete `~/.local/share/crix` and `~/.local/bin/crix`.

## First run

1. *CRIX: Set Up a Language*, in the Command Palette (`Ctrl+Shift+P`, `Cmd+Shift+P`), checks what your language needs.
2. *CRIX: Open an Example with a Bug* gives you an answer to try.
3. Click **Run in CRIX** above its `input:` comment. The CRIX tab opens beside the code.
4. Click **Why does it fail?** beside it.

## Use it with your own answers

**A LeetCode function:** paste the code into a file (`.c`, `.cpp`, `.py`, `.rs`, `.go`) and write an example input in a comment. Without one, CRIX asks.

```python
# input: nums = [2,7,11,15], target = 9
class Solution:
    def twoSum(self, nums, target):
```

Several `input:` comments each get their own **Run in CRIX**.

**A program that reads stdin:** keep its files in one folder. CRIX takes them by their names:

| File | |
|---|---|
| `name.cpp` | the program |
| `name.in` | its example input; CRIX offers to create it. Or write it in comment lines after `// stdin:` |
| `name_brute.py` or `brute.py` | a slow answer that is surely right, in any of the languages: with it, **Why does it fail?** finds wrong outputs too |
| `name_gen.py` or `gen.py` | reads `seed size` and prints an input, if your example has an unusual shape |

The slow answer and the generator work for LeetCode functions too. Without a slow answer, CRIX asks for one, or looks only for crashes and endless loops.

**Why does it fail?** tries hundreds of small inputs like your example and opens the smallest on which the answer fails. For a wrong output, it also lists where the value comes from: the line that printed it, back to the lines that made it, each with its calculation. A click opens that step.

While CRIX is open, the line that runs is marked in your code, and pointing at a variable shows its value at that step. Compiler errors and crashes are underlined. After a change, click *code changed* in the status bar to run it again. Unsaved changes are included.

## Commands and keys

| Command (*CRIX: …*) | Key (on a Mac, `Cmd` for `Ctrl`) |
|---|---|
| Run This Answer Step by Step | `Ctrl+Alt+X` |
| Find Why It Fails | `Ctrl+Alt+W` |
| Next Step, Previous Step | `Ctrl+Alt+.`, `Ctrl+Alt+,` |
| Run with Another Input | |
| Run the Changed Code | |
| Show the CRIX Tab | |
| Stop (or close the tab) | |
| Set Up a Language | |
| Install or Update CRIX (from the releases) | |

To change a key, search for *CRIX* in *Preferences: Open Keyboard Shortcuts*.

## Settings

| Setting | |
|---|---|
| `crix.runOnSave` | run again when the file is saved, while CRIX is open (off) |
| `crix.codeLens` | show **Run in CRIX** and **Why does it fail?** in the code (on) |
| `crix.arguments` | [options](https://github.com/ST3ALT4/crix#options) for the program, for example `["--max-steps=2000"]` |
| `crix.path` | another CRIX than the installed one, for example `~/crix/build/crix`; on Windows its path in WSL |
| `crix.wslDistribution` | Windows: the WSL distribution to use |

`crix.path` and `crix.arguments` work only in your user settings, not in those of a folder: a folder you download must not choose what runs.

## Windows

CRIX runs in WSL, the Linux that is a part of Windows. If yours is not turned on, CRIX shows how, in five steps, or turns it on for you; after that you never have to open it. Compilers you have on Windows (MinGW, Visual Studio) are not used: CRIX tells you how to get them in WSL. With several distributions, choose one in `crix.wslDistribution`. Your files can stay on Windows.

If you work in WSL yourself, with VS Code connected to it, you can also run `./install.sh --vscode` there.

## If something does not work

- **A tool is missing:** *CRIX: Set Up a Language* names it and shows how to install it.
- **"cannot find crix":** run *CRIX: Install or Update CRIX*, or set `crix.path`.
- **No Run in CRIX line:** the file needs an `input:` comment, or must be a whole program; the keys work without it. The language at the bottom right must be C, C++, Python, Rust or Go.
- **Nothing runs in a new folder:** CRIX runs code, so VS Code turns it off in folders you do not trust. Use *Workspaces: Manage Workspace Trust*.
- **Anything else:** *View: Output*, then *CRIX* in the list, shows what the program says.
