# CRIX

See how your LeetCode answer runs, step by step: its arrays, lists, trees and graphs, with a plain sentence for each step. For C, C++, Python, Rust and Go. Everything runs on your computer, in a sandbox.

This extension needs the `crix` program: [how to build it](https://github.com/ST3ALT4/crix#build). Set `crix.path` to it, unless it is on your PATH.

## Use

1. Open an answer. Write an example input in a comment, `// input: nums = [2,7,11,15], target = 9` (`#` in Python), or type one when CRIX asks.
2. Click **Run in CRIX** above that comment, press the CRIX button at the top right, or `Ctrl+Alt+X` (`Cmd+Alt+X`).
3. Step in the CRIX tab, or with `Ctrl+Alt+.` and `Ctrl+Alt+,`. The line that runs is marked in your code; point at a variable to see its value at that step.

Compiler errors and crashes are underlined in the code. After a change, click *code changed* in the status bar to run it again, or turn on `crix.runOnSave`. Several `input:` comments each get their own **Run in CRIX**.

## Windows

CRIX runs in WSL2. Install it with `wsl --install`, build `crix` inside it, and set `crix.path` to its path there, for example `~/crix/build/crix`. With several distributions, choose one in `crix.wslDistribution`. Your files can stay on Windows.
