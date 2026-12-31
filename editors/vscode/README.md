# CRIX

Why does your answer fail? CRIX finds a small input that breaks it, and shows the run step by step: its arrays, lists, trees and graphs, with a plain sentence for each step. For C, C++, Python, Rust and Go. Everything runs on your computer, in a sandbox.

It works with LeetCode functions and with programs that read stdin (CSES, Codeforces, Project Euler).

CRIX uses the compilers and debuggers of your computer. If one is missing for your language, it names it and shows how to install it, step by step, or does that for you if you like. *CRIX: Set Up a Language* checks at any time.

![CRIX stepping through an answer](https://raw.githubusercontent.com/ST3ALT4/crix/main/docs/demo.gif)

New here? *CRIX: Open an Example with a Bug* gives you one to try.

Your code is not sent anywhere, and CRIX collects no usage data. Only installing uses the network.

## Use

1. Open an answer. Write an example input in a comment, `// input: nums = [2,7,11,15], target = 9` (`#` in Python), or type one when CRIX asks.
2. Click **Run in CRIX** above that comment, press the CRIX button at the top right, or `Ctrl+Alt+X` (`Cmd+Alt+X`).
3. Step in the CRIX tab, or with `Ctrl+Alt+.` and `Ctrl+Alt+,`. The line that runs is marked in your code; point at a variable to see its value at that step.

For a program, put the example input in `name.in` beside `name.cpp`, or in comment lines after `// stdin:`.

## Why does it fail?

Click **Why does it fail?** or press `Ctrl+Alt+W` (`Cmd+Alt+W`). CRIX tries hundreds of small inputs like your example and opens the smallest that crashes or hangs. With a slow answer that is surely right, it finds wrong outputs too: call it `name_brute.py` (any of the languages) in the same folder, or choose a file when CRIX asks. If your example's shape is unusual, a `name_gen.py` that reads `seed size` and prints an input helps.

For a wrong output, CRIX also lists where the value comes from: the line that printed it, back to the lines that made it, each with its calculation. A click opens that step in the drawing.

## More

Compiler errors and crashes are underlined in the code. After a change, click *code changed* in the status bar to run it again, or turn on `crix.runOnSave`. Several `input:` comments each get their own **Run in CRIX**.

## Windows

CRIX runs in WSL, the Linux that is a part of Windows. If yours is not turned on, CRIX shows how, in five steps, or turns it on for you; after that you never have to open it. Compilers you have on Windows (MinGW, Visual Studio) are not used: CRIX tells you how to get them in WSL. For your own build, set `crix.path` to its path in WSL, for example `~/crix/build/crix`. With several distributions, choose one in `crix.wslDistribution`. Your files can stay on Windows.
