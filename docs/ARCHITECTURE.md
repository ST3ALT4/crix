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

Everything that touches the answer, from the harness to the JSON result, runs in a child `crix --stdio` of the page's server, so that a new run can stop the old one. It has the user's own rights: there is no sandbox.

---

## Where things are

Each header says what its module does. This is the order to read them in.

| Folder | What it does | Start at |
|---|---|---|
| `src/main.cpp`, `src/server/` | Options; the page's server; the engine (`crix --stdio`), which runs answers and turns steps into JSON. Messages: [PROTOCOL.md](PROTOCOL.md) | `engine.h` |
| `src/runtime/` | The harness around a function, and the trace: steps through the program with a debugger | `trace_pipeline.h`, `harness_generator.h`, `runtime_analyze.h` |
| `src/static/` | Facts from the source, and its variables from a language server (C, C++ and Rust) | `fact_extractor.h`, `program_graph.h` |
| `src/model/` | The render-plan model: its inputs and its decisions | `plan_model.h` |
| `src/visualizer/` | What to draw at a step, without saying how | `visual_model.h` |
| `src/check/` | "Why does it fail?": makes inputs like the example, runs them, keeps the best failure | `checker.h`, `input_maker.h` |
| `src/common/` | Languages, compilers, child processes, `--doctor` | `subprocess.h` |
| `ui/src/` | The page (Svelte), built by Bun into one file: `story.ts` tells the steps, `origin.ts` follows a wrong output back, `linked.ts` and `layout.ts` place the drawings | `App.svelte` |
| `editors/` | The Neovim plugin and the VS Code extension; both drive `crix --serve --stdio` | `init.lua`, `extension.js` |
| `tests/`, `ui/tests/`, `editors/*/test/` | `crix-test` has a `test_<suite>.cpp` for each suite. `test_app`, `test_answers` and `test_check` drive the built `crix` | `fixtures/answers.json` |
| `model/`, `tools/` | Training: Python scripts, and `crix-features`, which traces programs for them | "Render-plan model" below |
| `install.sh`, `cmake/`, `scripts/`, `.github/` | Install, libraries, packages, tests and releases | "Releases" below |

Things that are easy to break:

- `ui/src/args.ts` finds functions and arguments by the same rules as `harness_generator.cpp`. Change both.
- What `plan_features.cpp`, `fact_extractor.cpp` or the tracer give the model may not change without tracing the training programs again and training again.
- `display_text.cpp` and `rust_values.cpp` are for the drawings only: the model does not see what they change.
- cppdap has two bugs that are worked around: `pipe_stream.cpp` replaces its `dap::file()`, and `load_dap_types()` describes all message types before a session starts.
- When a wrong result turns up, add a case to `tests/fixtures/answers.json`.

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

The answers come from [doocs/leetcode](https://github.com/doocs/leetcode) by way of the Hugging Face dataset `olegshulyakov/doocs-leetcode-solutions`, licensed **CC-BY-SA-4.0**. Neither they nor traces of them are committed (`model/data/leetcode/data/` is git-ignored). Downloaded files are untrusted: parquet is read by `python3 -I _read_parquet.py`, which lives outside `data/raw/`, but `crix-features` compiles and runs the answers with your own rights.

**Test sets**, never used for training or selection: `reviewed_labels/` (60 LeetCode test programs, pre-filled by the labeller and corrected by Claude; to be checked by a person with `review.py`, and unscored until then), `real_labels/` (27 hand-labelled plain programs in `real_programs/`; the labeller's rules were tuned while looking at them) and the whole LeetCode test split (labeller's labels, so it measures agreement with the labeller).

**Reproduce** (a GPU helps; `uv sync` installs what `model/pyproject.toml` lists):
```bash
cmake -B build -DCRIX_MODEL_TOOLS=ON && cmake --build build -j4
cd model && uv sync && source .venv/bin/activate
cd data/leetcode && python3 fetch_leetcode.py && python3 build_arena.py --split train && python3 build_arena.py --split test
cd .. && for s in train test; do D=leetcode/data/arena/$s; python3 autolabel.py --labels $D/stubs --cache $D/features --out $D/labels; done
python3 ../real_eval.py                                  # trace the hand-labelled examples
cd ../plan && python3 compare.py                         # 3 seeds, choose on validation (GPU)
python3 export_onnx.py runs/CHOSEN/best.pt ../../models/plan && python3 test_parity.py runs/CHOSEN/best.pt ../../models/plan
python3 evaluate.py runs/CHOSEN/best.pt
```

---

## Releases

To release, set the new version in `CMakeLists.txt` and `editors/vscode/package.json`, write what changed under `## <version>` in `editors/vscode/CHANGELOG.md`, and push to `main`. Nothing else: when the version has no tag yet and the Linux tests pass, `test.yml` calls `release.yml`. That builds CRIX for Linux x64 and the extension for Linux and Windows x64 (the same program, in WSL), installs the package and runs two answers with it, then makes the tag `v<version>` and publishes on GitHub. Without a new version, a push only runs the tests.

macOS is tested but cannot stop a release. It, ARM and the extension shops can follow once macOS passes; `scripts/` can pack for them already. `release.yml` started by hand builds and tries everything, and publishes nothing.

The same here, for one system:

```bash
cmake -B build-release -DCMAKE_BUILD_TYPE=Release -DCRIX_SYSTEM_LIBS=OFF
cmake --build build-release -j4 --target crix crix-ui
scripts/package.sh build-release build-release/package     # crix with its libraries, model, page and debugpy
scripts/package_extension.sh linux-x64 build-release/package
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
