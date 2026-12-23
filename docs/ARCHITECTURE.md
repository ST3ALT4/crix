# CRIX Codebase & Architecture Guide

CRIX shows how a LeetCode answer runs. There is one flow: an answer and its example input → harness → trace → render plan → step-by-step view. This document maps the codebase for navigating between modules, understanding how a run becomes a page, and making changes.

---

## High-Level Pipeline

```mermaid
flowchart LR
    Src["LeetCode answer + example input"] --> Har["harness_generator"]
    Har --> Comp["compiler_helper"]
    Har --> LSP["program_graph (live language server)"]
    Comp --> DAP["runtime_analyze_dap (cppdap + lldb-dap / debugpy / dlv)"]
    DAP --> Trace["ExecutionTrace (StepRecord[])"]
    Trace --> Facts["fact_extractor (name-free facts)"]
    LSP --> Feat["plan_features (model inputs)"]
    Trace --> Feat
    Facts --> Feat
    Feat --> Model["PlanModel (ONNX: function.onnx, + program.onnx for Trace-BERT)"]
    Model --> Plan["RenderPlan per step"]
    Plan --> Graph["structure_graph (StructureGraph)"]
    Graph --> Adapter["TraceVisualAdapter (VisualScene)"]
    Adapter --> Json["engine (JSON result)"]
    Json --> Page["ui/ (sentences, SVG)"]
    Json --> Editor["editors/nvim, editors/vscode"]
```

---

## Directory & File Map

### 1. Entry Point & Reporting
| File | Responsibility |
|------|----------------|
| `src/main.cpp` | `parse_args()` (`--input`, `--function`, `--headless`, `--format`, `--out`, `--max-steps`, `--adapter`, `--lsp-server`, `--model`), `run_headless()`; otherwise starts the server (`--serve`, or by default, which also opens the browser) or the engine (`--stdio`). Without a render-plan model every run is refused. |
| `include/server/`, `src/server/` | `engine.cpp`: `crix --stdio`, runs answers and turns each step's `VisualScene` into JSON. `server.cpp`: `crix --serve`, one poll loop for the page (HTTP), the editor (stdin/stdout) and a child `crix --stdio`. Messages: [PROTOCOL.md](PROTOCOL.md). |
| `ui/` | The web page (Svelte, TypeScript, SVG), built by Bun into one file, `ui/dist/index.html`. `story.ts` turns the steps into sentences and picks the key steps, with `expr.ts` working out the conditions and assignments; `edit.ts` says which values can be changed; `graph.ts` turns neighbour lists and 0/1 matrices into graphs when the code walks them; `linked.ts` places lists, trees and graphs; `layout.ts` places the cells; `link.ts` connects the page to the server, or to the VS Code tab it is in. |
| `editors/nvim/` | The Neovim plugin (`:Crix`). |
| `editors/vscode/` | The VS Code extension (plain JavaScript, no build step): runs `crix --serve --stdio`, shows its page in a tab beside the code and marks the running line. `test/index.js` runs inside VS Code. |
| `include/report/report.h`, `src/report/report.cpp` | Prints headless summary tables and JSON reports (the plan of the trace's richest step). |

### 2. Common Models & Tooling (`include/common/`, `src/common/`)
| File | Key Symbols & Responsibility |
|------|------------------------------|
| `trace_model.h`, `trace_model.cpp` | `ExecutionTrace`, `StepRecord`, `StepDelta`, `ArrayMutation`, `StackFrameInfo`, `RuntimeValue`, `compute_delta()`. |
| `compiler_helper.h`, `compiler_helper.cpp` | `prepare_target()`, `detect_dap_adapter()` — compiles C/C++/Rust/Go with debug info. |
| `value_utils.h`, `value_utils.cpp` | String/number helpers: `parse_strict_int64`, `json_escape`, `to_lower`, `path_basename`, `compare_relation`, `has_dap_error`; `exe_dir()`, from which the model and the Python environment are found. |
| `temp_files.h`, `temp_files.cpp` | The run's temporary files, removed also when CRIX is interrupted. |
| `language.h`, `language.cpp` | `SourceLanguage`, `language_from_path()`, `lsp_language_id()`, `default_lsp_server()`, `default_dap_adapter()` — single source of per-language defaults. |
| `subprocess.h`, `subprocess.cpp` | `spawn_piped()` / `kill_and_reap()` — fork/exec with stdin/stdout pipes (used for DAP adapters and LSP servers). |

### 3. Static Analysis (`include/static/`, `src/static/`)
| File | Key Symbols & Responsibility |
|------|------------------------------|
| `lsp_client.h`, `lsp_client.cpp` | `LspClient` — JSON-RPC over a language server's stdio (requests, notifications, server-to-client requests). |
| `program_graph.h`, `program_graph.cpp` | `ProgramGraph`, `build_program_graph()`, `detect_lsp_server()` — one language-server session per program: symbols (kind, parameter flag, hover type, owner, enclosing function) and every occurrence, from `documentSymbol`, semantic tokens, `documentHighlight` and `hover`. Temp Cargo / Go module workspaces for rust-analyzer and gopls. `resolve(step, var)` maps a traced variable to its symbol by walking the call stack. |
| `fact_extractor.h`, `fact_extractor.cpp` | `facts::extract_static()`, `compute_step_facts()` — name-free per-variable flags (subscripted, compared, pushed, ...) and relations between a step's variables (indexes, compared-with, field-step-of, ...), plus dynamic delta / trend / in-bounds facts. |

### 4. Runtime Tracing & the Render-Plan Model (`include/runtime/`, `src/runtime/`, `include/model/`, `src/model/`)
| File | Key Symbols & Responsibility |
|------|------------------------------|
| `runtime_analyze.h`, `runtime_analyze.cpp` | `runtime_analyze_dap()`, `RuntimeConfig`, `MidRunOverride` — drives the debug adapter step by step, applies mid-run edits (`setVariable`, or an assignment behind a plain C pointer) and reads them back (`MidRunEdit`), and records `StepRecord`s (caller frames' locals merged in). Skips harness helper frames (`crix_h_*`), Python code values and dunders, and pages container children (max 256; garbage sizes of uninitialized containers are not fetched). |
| `trace_pipeline.h`, `trace_pipeline.cpp` | `run_answer()` — harness, then `run_trace_pipeline()`, then keeps only the answer's own steps (`keep_answer_steps()`, after planning, so the model sees the whole trace). `run_trace_pipeline()` — program graph → compile → DAP trace → facts → `PlanModel::plan_functions()`. Fails with `Failure::MODEL` when no model is loaded. `run_answer()` serves headless mode; `crix-features` uses `run_trace_pipeline()`. |
| `plan_features.h`, `plan_features.cpp` | `plan::program_input()`, `plan::function_inputs()` — the model's exact integer inputs (see "Render-plan model"). The only feature code: training reads these numbers from `crix-features --plan-inputs`. |
| `render_plan.h` | `Layout`, `Display`, `VarPlan`, `FunctionPlan` (the model's decisions for one function), `RenderPlan` (one step's view of them). |
| `plan_model.h`, `plan_model.cpp` | `PlanModel` — loads `plan.json`, `function.onnx` and, for a model that reads the code (`"kind": "bert"`), `program.onnx`; `plan_functions()` decides once per function, `step_plans()` looks each step's variables up in those decisions. `default_dir()`: `$CRIX_MODEL_DIR`, `<exe>/../models/plan`, `./models/plan`. |
| `complexity_estimator.h`, `complexity_estimator.cpp` | `ComplexityEstimator::estimate()` — heuristic Big-O estimation. |
| `harness_generator.h`, `harness_generator.cpp` | `load_answer()`, `generate_harness()`, `parse_example_inputs()` — read an answer file and wrap a pasted LeetCode answer (C, C++, Python, Rust, Go) with the problem's example input line: entry function chosen by parameter names, literals emitted from the signature's types, `ListNode` / `TreeNode` builders, LeetCode's C size / return-size conventions. |

### 5. Scenes (`include/visualizer/`, `src/visualizer/`)
| File | Key Symbols & Responsibility |
|------|------------------------------|
| `visual_model.h` | `VisualScene` (main structure, `companions`, `watches`), `VisualNode`, `VisualProperty`, `VisualPointer` — what to draw, without saying how. |
| `structure_graph.h`, `structure_graph.cpp` | `build_structure_graph()` — the drawable graph of one STRUCTURE variable in its planned layout (cells, a string's characters, linked nodes, a heap's implicit tree, adjacency lists / matrices, map entries); the plan's markers become pointer badges, cursors, range windows and grid focus cells. `build_recursion_graph()` for steps with no structure. |
| `trace_visual_adapter.h`, `trace_visual_adapter.cpp` | `TraceVisualAdapter::buildVisualScene()` — `StepRecord` + `RenderPlan` → `VisualScene`: primary structure, up to 3 companion structures, WATCH values; HIDE variables are left out. No name lists. |
| `visualizer_config.h` | The options of a run. |

### 6. Examples, Tests & Model Scripts (`examples/`, `tests/`, `tools/`, `model/`)
| Path | Responsibility |
|------|----------------|
| `examples/` | LeetCode answers in all five languages, each with an `input:` comment. |
| `tests/fixtures/` | Testcase JSONs and small programs for the tracing tests. |
| `tests/test_runner.cpp` | Test runner entrypoint for `crix-test` (`--filter=NAME`). |
| `tests/test_harness_gen.cpp` | Generates, compiles and runs LeetCode-style answers in C, C++, Python, Go and Rust (skips missing toolchains). |
| `tests/test_compiler_and_trace.cpp` | Compilation and trace delta tests. |
| `tests/test_visual_scene.cpp` | Swaps, comparisons and windows from a plan, caller-frame scope, companion structures. |
| `tests/test_server.cpp`, `ui/tests/` | Messages, HTTP parsing, edits; the page's sentences, expressions and layouts. |
| `tests/test_fact_extractor.cpp`, `tests/test_program_graph.cpp` | Facts; program graphs from clangd, gopls, pyright and rust-analyzer (skips missing servers). |
| `tests/test_plan_model.cpp` | Refusal without a model, plan helpers, structure graphs per layout, name-free model inputs. |
| `tools/crix_features.cpp` | `crix-features`: traces a program (or a LeetCode testcase with `--arena=`) and dumps per step the model inputs (`--plan-inputs`), labeller values (`--values`) and, with `--model=DIR`, raw and smoothed predictions. |
| `model/plan/` | The render-plan model: `features.py` (sizes + dump loading), `gcn.py` (staged GCN), `model.py` (Trace-BERT), `pretrain.py`, `train.py`, `compare.py` (trains and compares both), `export_onnx.py`, `evaluate.py`, `test_parity.py`. |
| `model/data/` | `labels.py` (the label schema), `LABELING.md`, `autolabel.py` (deterministic labeller), `real_programs/` + `real_labels/` (27 hand-labelled plain programs), `review.py` + `reviewed_labels/` (hand-checked LeetCode test programs), `leetcode/` (`fetch_leetcode.py`, `build_arena.py`; the corpus itself is never committed). |

---

## Render-plan model

For every variable the model decides, **once per function**, what CRIX draws (`model/data/LABELING.md`): a **layout** (SCALAR, ARRAY, GRID, LINKED_LIST, BINARY_TREE, NARY_TREE, GRAPH, STACK, QUEUE, HEAP, MAP_SET), a **display** (STRUCTURE, NODE_MARKER, INDEX_MARKER, RANGE_BOUND, WATCH, HIDE), a **target** for markers (which structure they point into) and a **primary** score. A variable of a caller is drawn as its own function decided. There is no rule-based fallback: without a model CRIX refuses to run.

**Status:** the staged GCN is trained (3 seeds, chosen on validation) and installed in `models/plan` (`function.onnx`, `plan.json`). Trace-BERT is implemented, not trained and not used. On the LeetCode test split, against the labeller's labels: layout F1 0.950 (common layouts), display F1 0.896, target accuracy 0.812, primary accuracy 0.926. On the 27 plain programs it is weaker (layout F1 0.678, display F1 0.738).

**Known gap:** Go lists and trees are drawn incompletely. `runtime_analyze.cpp` stops following Go pointers after two levels, and Delve gives deeper nodes only as addresses. Following them changes the model's inputs, so it needs the Go programs traced again and the model retrained.

**Inputs** (all computed in C++ by `plan_features.cpp`, dumped by `crix-features --plan-inputs`; Python never derives a feature):
- *Function*, per variable (its own, then its callers'): up to 16 distinct snapshots over the run, each with 19 categorical features (value kind, nesting, length, links to its own type, reachable nodes, changed / written, inner values that index the outer list, rectangular rows, integer bucket, delta, trend, in-bounds, call depth, ...); 19 fact flags from a lexical scan of the source; the hashed debugger type; and 9 relations to the other variables, weighted by the share of steps where they hold (indexes, compared with, assigned from, field step of, iterates, passed together, alias, points into, node of).
- *Program* (Trace-BERT only), from the live-LSP program graph: the source's lexemes. An occurrence of a program symbol becomes an anonymous slot id plus its role; other lexemes are hashed into 4,096 buckets. Variable, function and field names never reach the model; type names do.

**Candidates:**

| | Staged GCN (`gcn.py`) | Trace-BERT (`model.py`) |
|---|---|---|
| Reads | the function input | the function input and the code |
| Structure | 1. layout classifier; 2. first guess at the primary; 3. three relational graph layers over the 9 relations in both directions (R-GCN, Schlichtkrull et al. 2018); 4. a second pass with the same weights, fed the first pass's answers and its targets as edges | 4-layer transformer over the lexemes, pooled per symbol; 3-layer transformer over the variables with a learned attention bias per (relation, head) (GREAT, Hellendoorn et al. 2020) |
| Pretraining | none | optional (`pretrain.py`): hidden lexemes, hidden symbol uses, hidden runtime states (compare TRACED, Ding et al. 2024) |
| Size | d = 128, 1.39M parameters | d = 192, 5.72M parameters |
| Files | `function.onnx` | `program.onnx` + `function.onnx` |

**Data:** LeetCode answers in C, C++, Python, Rust and Go (`fetch_leetcode.py`), each wrapped with its problem's first example input by the harness and traced exactly as a user's run (`build_arena.py`), then labelled by the deterministic labeller (`autolabel.py`: SCIP occurrences + trace values, no LLM). Labels it marks uncertain weigh 0.3 in the loss and are left out of validation. Validation holds out 10% of the problems, all their answers together.

**Test sets**, never used for training or selection: `reviewed_labels/` (60 LeetCode test programs, pre-filled by the labeller, corrected by Claude, then checked by a person with `review.py`), `real_labels/` (27 hand-labelled plain programs in `real_programs/`; the labeller's rules were tuned while looking at them) and the whole LeetCode test split (labeller's labels, so it measures agreement with the labeller).

**Reproduce:**
```bash
cd model/data/leetcode && python3 fetch_leetcode.py && python3 build_arena.py --split train && python3 build_arena.py --split test
cd .. && for s in train test; do D=leetcode/data/arena/$s; python3 autolabel.py --labels $D/stubs --cache $D/features --out $D/labels; done
python3 ../real_eval.py                                  # trace the hand-labelled examples
cd ../plan && python3 compare.py                         # pretrain, 3 seeds of each candidate, choose on validation (GPU)
python3 export_onnx.py runs/CHOSEN/best.pt ../../models/plan && python3 test_parity.py runs/CHOSEN/best.pt ../../models/plan
python3 evaluate.py runs/CHOSEN/best.pt --baseline runs/v2_predictions.json
```

---

## Key Code Flows

### How a Step Is Shown
1. `result_message()` in `engine.cpp` builds a `VisualScene` for every step and sends them all as one JSON `result`.
2. `App.svelte` passes it through `withGraphs()` and `tell()`: one sentence per step, and which steps are worth a stop.
3. `SceneView.svelte` draws the step's scenes with `Cells`, `Grid` or `Linked`; CSS transitions move what changed place.
4. The page tells the server where it is (`step`), which passes it on to the editor.

### How Changing a Value Works
1. A click on a value sends `rerun` with the input and all edits: step of the whole trace, name, literal.
2. `server.cpp` adds the code of the last `run` and gives it to the engine; a page can never send code.
3. `runtime_analyze_dap()` writes the value just before that step's line runs, reads the frame again and records a `MidRunEdit` with what the program then holds.
4. The new `result` lists the edits; the page returns to the step.
