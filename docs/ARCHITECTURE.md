# CRIX Codebase & Architecture Guide

CRIX shows how an answer runs, and looks for the input on which it fails. There is one flow: an answer (a LeetCode function, or a program that reads stdin, which needs no harness) and its example input → harness → trace → render plan → step-by-step view. This document maps the codebase for navigating between modules, understanding how a run becomes a page, and making changes.

---

## High-Level Pipeline

```mermaid
flowchart LR
    Src["answer + example input"] --> Har["harness_generator"]
    Src -->|"check"| Search["check/ (many inputs, no debugger)"]
    Search -->|"failing input"| Har
    Har --> Comp["compiler_helper"]
    Har --> LSP["program_graph (live language server)"]
    Comp --> DAP["runtime_analyze_dap (cppdap + lldb-dap / debugpy / dlv)"]
    DAP --> Trace["ExecutionTrace (StepRecord[])"]
    Trace --> Facts["fact_extractor (name-free facts)"]
    LSP --> DAP
    Trace --> Feat["plan_features (model inputs)"]
    Facts --> Feat
    Feat --> Model["PlanModel (ONNX: function.onnx)"]
    Model --> Plan["RenderPlan per step"]
    Plan --> Graph["structure_graph (StructureGraph)"]
    Graph --> Adapter["trace_visual_adapter (VisualScene)"]
    Adapter --> Json["engine (JSON result)"]
    Json --> Page["ui/ (sentences, SVG)"]
    Json --> Editor["editors/nvim, editors/vscode"]
```

The page's server runs as the user started it. Everything that touches the answer, from the harness to the JSON result, runs in a child `crix --stdio` inside the sandbox (`sandbox.cpp`).

---

## Directory & File Map

### 1. Entry Point, Server & Page
| File | Responsibility |
|------|----------------|
| `src/main.cpp` | `parse_args()` (`--input`, `--stdin`, `--check`, `--reference`, `--generator`, `--doctor`, `--function`, `--max-steps`, `--adapter`, `--lsp-server`, `--model`, `--allow-read`, `--no-sandbox`), `run_boxed()` starts crix again in the sandbox for `--stdio`; otherwise starts the server (`--serve`, or by default, which also opens the browser; without an answer the page sends the code) or the engine (`--stdio`). Without a render-plan model every run is refused. |
| `include/server/`, `src/server/` | `engine.cpp`: `crix --stdio`, runs answers and turns each step's `VisualScene` into JSON. `server.cpp`: `crix --serve`, one poll loop for the page (HTTP), the editor (stdin/stdout) and a child `crix --stdio`. Messages: [PROTOCOL.md](PROTOCOL.md). |
| `ui/` | The web page (Svelte, TypeScript, SVG), built by Bun into one file, `ui/dist/index.html`. `story.ts` turns the steps into sentences and picks the key steps, with `expr.ts` working out the conditions and assignments, `origin.ts` following a wrong output back to the lines that made it, and `callbacks.ts` following the functions that library code calls (a sort's comparator); `edit.ts` says which values can be changed; `graph.ts` turns neighbour lists and 0/1 matrices into graphs when the code walks them; `linked.ts` places lists, trees and graphs; `layout.ts` places the cells and says which structures are drawn; `args.ts` finds the functions in the code and their arguments, for the test case boxes, by the same rules as `harness_generator.cpp`; `draft.ts` holds what the reader writes, in `CodeBox.svelte` (CodeMirror) and `TestCase.svelte`; `language.ts` guesses its language; `protocol.ts` has the message types; `link.ts` connects the page to the server, or to the VS Code tab it is in. |
| `editors/nvim/` | The Neovim plugin (`:Crix`). |
| `editors/vscode/` | The VS Code extension (plain JavaScript, no build step). `crix.js` starts `crix --serve --stdio`, on Windows through `wsl.exe`; `setup.js` checks that the tools for a language are there, before the first run, and else shows how to get them or gets them; `answers.js` reads example inputs, compiler messages and what `--doctor` says; `extension.js` shows the page in a tab beside the code and does the rest (running line, underlined errors, hover, status bar, "Run in CRIX" lines). `test/index.js` runs inside VS Code, `test/*.test.js` without it. |

### 2. Common Models & Tooling (`include/common/`, `src/common/`)
| File | Key Symbols & Responsibility |
|------|------------------------------|
| `trace_model.h`, `trace_model.cpp` | `ExecutionTrace`, `StepRecord`, `StepDelta`, `ArrayMutation`, `StackFrameInfo`, `RuntimeValue`, `compute_delta()`; `RunEnding`: finished, crashed, stalled or cut at the step limit, and why. |
| `compiler_helper.h`, `compiler_helper.cpp` | `prepare_target()`, `detect_dap_adapter()` — compiles C/C++/Rust/Go with debug info, in a folder of its own that goes with the `CompiledTarget`. |
| `value_utils.h`, `value_utils.cpp` | String/number helpers: `parse_strict_int64`, `json_escape`, `to_lower`, `path_basename`, `has_dap_error`, `read_text_file`; `exe_dir()`, from which the model and the Python environment are found. |
| `display_text.h`, `display_text.cpp` | `display_text()` — a value as a cell shows it: pairs and tuples alike in every language, the held value of a node. For drawings only; the model never sees it. |
| `temp_files.h`, `temp_files.cpp` | `TempFile`, `TempDir` — deleted with their owner, and by `remove_all_temp_files()` when CRIX is interrupted. |
| `unique_fd.h`, `scoped_signals.h` | `UniqueFd` closes its descriptor; `ScopedSignals` puts the old signal handlers back. |
| `doctor.h`, `doctor.cpp` | `extend_path()` — the usual homes of compilers (`~/.cargo/bin`, `/usr/lib/llvm-*/bin`, ...) at the end of `$PATH`; `print_doctor()` — which tools are missing and what installs them. |
| `language.h`, `language.cpp` | `SourceLanguage`, `language_from_path()`, `language_from_name()`, `language_id()`, `default_lsp_server()`, `default_dap_adapter()` — single source of per-language defaults. |
| `sandbox.h`, `sandbox.cpp` | `run_in_sandbox()` — crix once more, with `--no-sandbox`, inside a box: `bwrap` and `systemd-run` on Linux, `sandbox-exec` with a `profile()` on macOS. `Visible` picks what is shown: system folders, the tools found on `$PATH`, crix, its model and its `.venv`. `sandbox_problem()` says why there can be none. |
| `subprocess.h`, `subprocess.cpp` | `Subprocess` — a child process with stdin/stdout pipes, killed and reaped with its owner (debug adapters, language servers, the engine); `spawn_shell()` does so for a compiler and all it starts; `program_exists()`. |

### 3. Static Analysis (`include/static/`, `src/static/`)
| File | Key Symbols & Responsibility |
|------|------------------------------|
| `lsp_client.h`, `lsp_client.cpp` | `LspClient` — JSON-RPC over a language server's stdio (requests, notifications, server-to-client requests). |
| `program_graph.h`, `program_graph.cpp` | `ProgramGraph`, `build_program_graph()`, `detect_lsp_server()` — one language-server session per program: symbols (kind, parameter flag, position, enclosing function), from `documentSymbol` and semantic tokens. A temporary Cargo project for rust-analyzer. C, C++ and Rust only: the other debuggers list a variable once it has a value. |
| `fact_extractor.h`, `fact_extractor.cpp` | `facts::extract_static()`, `compute_step_facts()` — name-free per-variable flags (subscripted, compared, pushed, ...) and relations between a step's variables (indexes, compared-with, field-step-of, ...), plus dynamic delta / trend / in-bounds facts. |

### 4. Runtime Tracing & the Render-Plan Model (`include/runtime/`, `src/runtime/`, `include/model/`, `src/model/`)
| File | Key Symbols & Responsibility |
|------|------------------------------|
| `runtime_analyze.h`, `runtime_analyze.cpp` | `runtime_analyze_dap()`, `RuntimeConfig`, `MidRunOverride` — `Stepper` drives a `DebugSession` step by step and records `StepRecord`s (caller frames' locals merged in). Skips harness helper frames (`crix_h_*`). |
| `debug_session.h`, `debug_session.cpp` | `DebugSession` — owns the adapter process, its watchdog, the connection and cppdap's session, and takes them down in order however a trace ends. Tells a crash, with its reason, from a normal end. `DebugTarget`: how a language and its adapter differ; it also sets a breakpoint in each multi-line C++ lambda, because the debugger steps over the library code (`std::function`, `sort`) that calls it. |
| `debug_adapter.h`, `debug_adapter.cpp` | The debug adapter as a process: its command line, Python hooks and Rust formatters, `connect_adapter()` (pipes, or TCP for dlv), `AdapterWatchdog` (memory limit). |
| `pipe_stream.h`, `pipe_stream.cpp` | The adapter's pipes for cppdap, in place of its own `dap::file()`, which can free the stream while it is still being read. |
| `dap_request.h` | `await_response()` — waits for an answer, and gives up when the adapter dies or drops one. |
| `value_reader.h`, `value_reader.cpp` | `read_variable()` — a debugger variable as a `RuntimeValue`: unwraps Rust's smart pointers, leaves out Python code values and dunders, reads at most 256 children (`RuntimeValue::total` says how many there are) and none of an uninitialized container's garbage size. Also C's multi-dimensional variable-length arrays and return values. |
| `rust_values.h`, `rust_values.cpp` | `settle_rust_values()` — the debugger goes on showing Rust variables that were moved or dropped; they keep their last real value. For the display, after planning. |
| `live_locals.h`, `live_locals.cpp` | `LiveLocals` — which C / C++ / Rust locals are initialized yet. |
| `mid_run_edit.h`, `mid_run_edit.cpp` | `write_value()` — changes a value of the running program (`setVariable`, or an assignment behind a plain C pointer); `recorded_value()` reads it back. |
| `dap_types.h`, `dap_types.cpp` | `CrixLaunchRequest`; `load_dap_types()` — describes every DAP message type before a session starts, because cppdap does that lazily and without a lock (it corrupted the heap about once in 40 runs). |
| `trace_pipeline.h`, `trace_pipeline.cpp` | `run_answer()` — harness, then `run_trace_pipeline()`, then keeps only the answer's own steps (`keep_answer_steps()`, after planning, so the model sees the whole trace). `run_trace_pipeline()` — program graph → compile → DAP trace → facts → `PlanModel::plan_functions()`. Fails with `Failure::MODEL` when no model is loaded. `crix` uses `run_answer()`, `crix-features` uses `run_trace_pipeline()`. |
| `plan_features.h`, `plan_features.cpp` | `plan::function_inputs()` — the model's exact integer inputs (see "Render-plan model"). The only feature code: training reads these numbers from `crix-features --plan-inputs`. |
| `render_plan.h` | `Layout`, `Display`, `VarPlan`, `FunctionPlan` (the model's decisions for one function), `RenderPlan` (one step's view of them). |
| `plan_model.h`, `plan_model.cpp` | `PlanModel` — loads `plan.json` and `function.onnx`; `plan_functions()` decides once per function, `step_plans()` looks each step's variables up in those decisions. `default_dir()`: `$CRIX_MODEL_DIR`, else `<exe>/../models/plan`. |
| `harness_generator.h`, `harness_generator.cpp` | `load_answer()`, `generate_harness()`, `parse_example_inputs()` — read an answer file and wrap a pasted LeetCode answer (C, C++, Python, Rust, Go) with the problem's example input line: entry function chosen by parameter names, literals emitted from the signature's types. `pos` makes a list cyclic; `p` and `q` are found in the tree by value. An input that does not fit is refused with a reason (`Misfit`), as are `Node` problems and class designs such as LRUCache. |
| `answer_lines.h`, `answer_lines.cpp` | `AnswerLines` — where the answer's lines are in the harness; puts line numbers, and what compilers and crashes say, in terms of the answer. |
| `harness_code.h`, `harness_code.cpp` | Reads the answer without a compiler: `find_functions()`, parameters and `canonical()` types. |
| `harness_emit.h`, `harness_emit.cpp` | `emit_harness()` — the program text per language: literals, `ListNode` / `TreeNode` builders, LeetCode's C size / return-size conventions. |

### 5. Why It Fails (`include/check/`, `src/check/`)
| File | Responsibility |
|------|----------------|
| `input_maker.h`, `function_inputs.cpp`, `stdin_inputs.cpp` | `like_arguments()`, `like_stdin()` — new inputs with the shape of an example. For stdin the shape is read first: which numbers say how many lines or values follow. `loose` inputs drop what may be a coincidence (sorted, distinct, at most `n`). |
| `patterns.h`, `patterns.cpp` | `Numbers`, `Words`, `Pairs` — what the values of an example have in common (sorted, distinct, one length, no loops), and new values like them. For both makers above. |
| `checker.h`, `checker.cpp` | `find_failure()` — runs the answer, compiled with sanitizers, beside the reference; prefers failures that the problem surely allows, then small ones. Functions are compiled once for about 60 inputs (`build_batch_source()` in `harness_generator.cpp`, results printed by `show_builder()` in `harness_emit.cpp`). An input on which the reference fails is skipped. `step_of()` finds the traced step to show. |

### 6. Scenes (`include/visualizer/`, `src/visualizer/`)
| File | Key Symbols & Responsibility |
|------|------------------------------|
| `visual_model.h` | `VisualScene` (main structure, `companions`, `watches`), `VisualNode`, `VisualProperty`, `VisualPointer` — what to draw, without saying how. |
| `structure_graph.h`, `structure_graph.cpp` | `build_structure_graph()` — the drawable graph of one STRUCTURE variable in its planned layout (cells, a string's characters, linked nodes, a heap's implicit tree, adjacency lists / matrices, map entries); the plan's markers become pointer badges, cursors, range windows and a grid's row and column markers. |
| `trace_visual_adapter.h`, `trace_visual_adapter.cpp` | `build_visual_scene()` — `StepRecord` + `RenderPlan` → `VisualScene`: primary structure, every other planned structure as a companion (the page decides which are drawn large), WATCH values; HIDE variables are left out. No name lists. |

### 7. Examples, Tests & Model Scripts (`examples/`, `tests/`, `tools/`, `model/`)
| Path | Responsibility |
|------|----------------|
| `examples/` | LeetCode answers in all five languages, each with an `input:` comment; `programs/`: programs that read stdin, one with a bug and its slow reference. |
| `install.sh`, `scripts/package.sh`, `.github/workflows/release.yml` | A tag `v*` packs crix with its libraries, model, page and debugpy, and publishes that; `scripts/package_extension.sh` puts it into the VS Code extension of each system; `install.sh` installs it without VS Code, and puts it into WSL for the extension on Windows. |
| `tests/fixtures/` | Testcase JSONs and small programs for the tracing tests. |
| `tests/test_runner.cpp` | Test runner entrypoint for `crix-test` (`--filter=NAME`). |
| `tests/test_harness_gen.cpp` | Generates, compiles and runs LeetCode-style answers in C, C++, Python, Go and Rust (skips missing toolchains). |
| `tests/test_compiler_and_trace.cpp` | Compilation and trace delta tests. |
| `tests/test_tracing.cpp` | Real programs through the debug adapters: values that are hard to read or have to be rebuilt. |
| `tests/test_visual_scene.cpp` | Changed cells and windows from a plan, caller-frame variables, companion and empty structures. |
| `tests/test_server.cpp`, `ui/tests/` | Messages, HTTP parsing, edits; the page's sentences, expressions and layouts. |
| `tests/test_fact_extractor.cpp`, `tests/test_program_graph.cpp` | Facts; program graphs from clangd and rust-analyzer (skips missing servers). |
| `tests/test_common.cpp` | Debugger texts, child processes, temporary files and deltas. |
| `tests/test_structure_graph.cpp` | Empty, cyclic, ragged, cut-off and unreadable structures in every layout. |
| `tests/test_app.cpp` | The built `crix` end to end: options, `--stdio` and `--serve` messages, errors, crashes, endless runs, edits, cancelling, no files left behind, and an answer that tries to leave the sandbox. |
| `tests/test_answers.cpp`, `tests/fixtures/answers.json` | Answers whose result, crash or refusal is known, run by the real `crix`. Add a case when a wrong result turns up. |
| `tests/test_check.cpp` | Outputs, crash messages and made inputs; answers with known bugs, and programs with globals, run by the real `crix`. |
| `editors/nvim/test/run.lua` | The Neovim plugin in a real Neovim, with a stand-in for the page. |
| `tests/test_plan_model.cpp` | Refusal without a model, plan helpers, structure graphs per layout, name-free model inputs. |
| `tools/crix_features.cpp` | `crix-features`: traces a program (or a LeetCode testcase with `--arena=`) and dumps per step the model inputs (`--plan-inputs`), labeller values (`--values`) and, with `--model=DIR`, raw and smoothed predictions. |
| `model/plan/` | The render-plan model: `features.py` (sizes + dump loading), `model.py` (the staged GCN), `train.py`, `compare.py` (trains three seeds, picks one), `export_onnx.py`, `evaluate.py`, `test_parity.py`. |
| `model/data/` | `labels.py` (the label schema), `LABELING.md`, `autolabel.py` (deterministic labeller; `scip_index.py` runs the SCIP indexers it needs), `sonnet_label.py` (labels by Claude Sonnet, to compare with; not used for training), `real_programs/` + `real_labels/` (27 hand-labelled plain programs), `review.py` + `reviewed_labels/` (LeetCode test programs to check by hand; only the list of programs is here), `leetcode/` (`fetch_leetcode.py`, `build_arena.py`; the corpus itself is never committed). |

---

## Render-plan model

For every variable the model decides, **once per function**, what CRIX draws (`model/data/LABELING.md`): a **layout** (SCALAR, ARRAY, GRID, LINKED_LIST, BINARY_TREE, NARY_TREE, GRAPH, STACK, QUEUE, HEAP, MAP_SET), a **display** (STRUCTURE, NODE_MARKER, INDEX_MARKER, RANGE_BOUND, WATCH, HIDE), a **target** for markers (which structure they point into) and a **primary** score. A variable of a caller is drawn as its own function decided. There is no rule-based fallback: without a model CRIX refuses to run. `settle_layouts()` then corrects a layout that contradicts the type (a `std::map` drawn as an array, a node with a list of children as a binary tree); `crix-features --plan-inputs` shows the model alone, `--settle` the result.

**Status:** the staged GCN is trained (3 seeds, chosen on validation) and installed in `models/plan` (`function.onnx`, `plan.json`). On the LeetCode test split, against the labeller's labels: layout F1 0.950 (common layouts), display F1 0.896, target accuracy 0.812, primary accuracy 0.926 (0.877 without the harness's own `main`, which is always easy). On the 27 plain programs it is weaker (layout F1 0.678, display F1 0.738).

**Known gap:** Go lists and trees are drawn incompletely. `value_reader.cpp` stops following Go pointers after two levels, and Delve gives deeper nodes only as addresses. Following them changes the model's inputs, so it needs the Go programs traced again and the model retrained.

**Globals** a function uses count as its own variables (`GlobalNames` in `harness_code.cpp` says which, `read_global()` cuts large arrays to the part in use). The model was not trained on any; it decides from values and use, as for locals.

**Inputs** (all computed in C++ by `plan_features.cpp`, dumped by `crix-features --plan-inputs`; Python never derives a feature):
- Per variable (its own, then its callers'): up to 16 distinct snapshots over the run, each with 19 categorical features (value kind, nesting, length, links to its own type, reachable nodes, changed / written, inner values that index the outer list, rectangular rows, integer bucket, delta, trend, in-bounds, call depth, ...); 19 fact flags from a lexical scan of the source; the hashed debugger type; and 9 relations to the other variables, weighted by the share of steps where they hold (indexes, compared with, assigned from, field step of, iterates, passed together, alias, points into, node of).
- The code itself and variable, function and field names never reach the model; type names do, hashed into 4,096 buckets.

**The model** (`model.py`), a staged relational GCN with 1.39M parameters (d = 128):
1. Each variable's snapshots are pooled over time and joined with its type and flags.
2. A classifier gives a first layout, and from it a first guess at the primary.
3. Three relational graph layers over the 9 relations, in both directions (R-GCN, Schlichtkrull et al. 2018), give layout, display, target and primary.
4. A second pass with the same weights gets the first pass's answers, and its targets as edges, so that it can correct them.

**Data:** LeetCode answers in C, C++, Python, Rust and Go (`fetch_leetcode.py`), each wrapped with its problem's first example input by the harness and traced exactly as a user's run (`build_arena.py`), then labelled by the deterministic labeller (`autolabel.py`: SCIP occurrences + trace values, no LLM). Labels it marks uncertain weigh 0.3 in the loss and are left out of validation. Validation holds out 10% of the problems, all their answers together.

**Test sets**, never used for training or selection: `reviewed_labels/` (60 LeetCode test programs, pre-filled by the labeller and corrected by Claude; to be checked by a person with `review.py`, and unscored until then), `real_labels/` (27 hand-labelled plain programs in `real_programs/`; the labeller's rules were tuned while looking at them) and the whole LeetCode test split (labeller's labels, so it measures agreement with the labeller).

**Reproduce:**
```bash
cd model/data/leetcode && python3 fetch_leetcode.py && python3 build_arena.py --split train && python3 build_arena.py --split test
cd .. && for s in train test; do D=leetcode/data/arena/$s; python3 autolabel.py --labels $D/stubs --cache $D/features --out $D/labels; done
python3 ../real_eval.py                                  # trace the hand-labelled examples
cd ../plan && python3 compare.py                         # 3 seeds, choose on validation (GPU)
python3 export_onnx.py runs/CHOSEN/best.pt ../../models/plan && python3 test_parity.py runs/CHOSEN/best.pt ../../models/plan
python3 evaluate.py runs/CHOSEN/best.pt
```

---

## Key Code Flows

### How a Step Is Shown
1. `result_message()` in `engine.cpp` builds a `VisualScene` for every step and sends them all as one JSON `result`.
2. `App.svelte` passes it through `withGraphs()` and `tell()`: one sentence per step, and which steps are worth a stop. A condition is worked out by `expr.ts` and only told if the line that ran next agrees (`wentIn()`); otherwise the sentence leaves it out.
3. `SceneView.svelte` draws the step's scenes with `Cells`, `Grid` or `Linked`; CSS transitions move what changed place.
4. The page tells the server where it is (`step`), which passes it on to the editor.

### How Changing a Value Works
1. A click on a value sends `rerun` with the input and all edits: step of the whole trace, name, literal.
2. `server.cpp` adds the code of the last `run` and gives it to the engine. New code comes as a `run`: from the editor, or from the page's code box when no editor is connected. Every `run` has a number, and a `step` or `rerun` about an older one is refused (409).
3. `runtime_analyze_dap()` writes the value just before that step's line runs, reads the frame again and records a `MidRunEdit` with what the program then holds.
4. The new `result` lists the edits; the page returns to the step.
