# CRIX Codebase & Architecture Guide

This document provides a fast, structured map of the CRIX codebase for navigating between modules, understanding the execution-to-animation pipeline, and making changes.

---

## High-Level Pipeline

```mermaid
flowchart LR
    Src["Source File / Arena Code"] --> Comp["compiler_helper / harness_generator"]
    Src --> LSP["lsp_analyzer (clangd, etc.)"]
    Comp --> DAP["runtime_analyze_dap (cppdap + lldb-dap)"]
    DAP --> Trace["ExecutionTrace (StepRecord[])"]
    LSP --> Trace
    Trace --> Infer["topology_inferrer + topology_detector"]
    Infer --> Adapter["TraceVisualAdapter (VisualScene)"]
    Adapter --> Anim["AnimationEngine + LayoutBuilder (BuiltLayout)"]
    Anim --> GPU["SceneRenderer (Vulkan SDF Shaders)"]
    Anim --> UI["UIOverlay (ImGui Overlays & Controls)"]
```

---

## Directory & File Map

### 1. Entry Point & Reporting
| File | Responsibility |
|------|----------------|
| `src/main.cpp` | `parse_args()` (`--headless`, `--format`, `--out`, `--max-steps`, `--adapter`, `--lsp-server`) and `run_headless()`; otherwise launches the GUI via `run_visualizer()`. |
| `include/report/report.h`, `src/report/report.cpp` | Prints headless summary tables and JSON reports. |

### 2. Common Models & Tooling (`include/common/`, `src/common/`)
| File | Key Symbols & Responsibility |
|------|------------------------------|
| `trace_model.h`, `trace_model.cpp` | `ExecutionTrace`, `StepRecord`, `StepDelta`, `ArrayMutation`, `StackFrameInfo`, `RuntimeValue`, `compute_delta()`. |
| `compiler_helper.h`, `compiler_helper.cpp` | `prepare_target()`, `detect_dap_adapter()` — compiles C/C++/Rust/Go with debug info. |
| `value_utils.h`, `value_utils.cpp` | String/number helpers: `parse_strict_int64`, `json_escape`, `to_lower`, `path_basename`, `compare_relation`, `has_dap_error`. |
| `language.h`, `language.cpp` | `SourceLanguage`, `language_from_path()`, `lsp_language_id()`, `default_lsp_server()`, `default_dap_adapter()` — single source of per-language defaults. |
| `subprocess.h`, `subprocess.cpp` | `spawn_piped()` / `kill_and_reap()` — fork/exec with stdin/stdout pipes (used for DAP adapters and LSP servers). |

### 3. Static Analysis (`include/static/`, `src/static/`)
| File | Key Symbols & Responsibility |
|------|------------------------------|
| `lsp_analyzer.h`, `lsp_analyzer.cpp` | `lsp_analyze()`, `annotate_trace()`, `detect_lsp_server()` — queries LSP servers for symbol scopes and kinds. |

### 4. Runtime Tracing & Topology Inference (`include/runtime/`, `src/runtime/`)
| File | Key Symbols & Responsibility |
|------|------------------------------|
| `runtime_analyze.h`, `runtime_analyze.cpp` | `runtime_analyze_dap()`, `RuntimeConfig`, `MidRunOverride` — drives `lldb-dap` step-by-step, applies mid-run variable overrides, and records `StepRecord`s. |
| `trace_pipeline.h`, `trace_pipeline.cpp` | `run_trace_pipeline()` — LSP → compile → DAP trace → `annotate_trace()`; shared by headless mode, the Explorer loader and the Arena runner. |
| `topology_detector.h`, `topology_detector.cpp` | `DSATopology`, `TopologyGraph` — builds `TopologyNode`/`TopologyEdge` graphs and detects `window_start`, `window_end`, `focus_index`, `compare_a`, `compare_b`. |
| `topology_inferrer.h`, `topology_inferrer.cpp` | `TopologyInferrer` — in-process (string-feature heuristics; optional ONNX behind `CRIX_HAS_ONNX`) variable role (`PRIMARY_ROOT`, `INDEX_CURSOR`, `WINDOW_BOUND`) and topology classification. |
| `behavior_analyzer.h`, `behavior_analyzer.cpp` | Extracts behavioral features across trace steps for ML inference. |
| `complexity_estimator.h`, `complexity_estimator.cpp` | `ComplexityEstimator::estimate()` — heuristic Big-O estimation. |
| `harness_generator.h`, `harness_generator.cpp` | `generate_harness()`, `detect_harness_language()` — wrap LeetCode-style Arena snippets in runnable harnesses. |

### 5. Visualizer, Animation Engine & Vulkan (`include/visualizer/`, `src/visualizer/`, `shaders/`)
| File | Key Symbols & Responsibility |
|------|------------------------------|
| `visualizer_app.h`, `visualizer_app.cpp` | `VisualizerApp` — SDL3/Vulkan main loop, async trace loading, `MidRunOverride` re-tracing, adaptive playback pacing (`step_speed_factor`, `transition_duration`). |
| `visual_model.h` | `VisualScene`, `VisualNode`, `VisualProperty`, `VisualPointer` — decoupled UI-agnostic scene representation. |
| `trace_visual_adapter.h`, `trace_visual_adapter.cpp` | `TraceVisualAdapter::buildVisualScene()` & `discoverDataStructures()` — maps `StepRecord` + `TopologyGraph` to `VisualScene`, including caller-frame fallback (`scope_source`), narration, and `compare_summary`. |
| `anim_engine.h`, `anim_engine.cpp` | `AnimationEngine` — `easeSmooth()`, `evaluateEdges()`, `renderTextOverlays()`, `computeFitCamera()`, `hitTest()`, `resetTransitions()`. |
| `layout_builders.cpp` | `AnimationEngine::buildLayout()` & `LayoutBuilder` — computes world-space geometry for Linked Lists, Trees, Graphs, Grids, Stacks, Queues, Hash Maps, Recursion Trees, and Arrays (swap arcs, comparison brackets, active-window frames). |
| `scene_renderer.h`, `scene_renderer.cpp` | `SceneRenderer` — manages Vulkan UBO/SSBO buffers (`NodeInstanceData`, `EdgeInstanceData`) and issues instanced SDF draw calls. |
| `vk_context.h`, `vk_context.cpp` | `VulkanContext` — SDL3 window, Vulkan instance/device/swapchain, input/scroll/cursor state. |
| `vk_pipeline.h`, `vk_pipeline.cpp` | `VulkanPipeline` — loads the compiled `.spv` (from `<exe dir>/shaders/` first) and configures graphics pipelines. |
| `theme.h` | Shared ImGui accent colours and `theme::ToggleButton()`. |
| `ui_overlay.h`, `ui_overlay.cpp` | `UIOverlay`, `UIPlaybackState`, `SceneCache` — manages `ensureSceneCache()`, trace handoff, and frame rendering. |
| `ui_overlay_explorer.cpp` | Explorer UI: top bar, canvas interaction, scope transition banners, **Variables Island** (`VariablesIsland`) with mid-run editing, Inspector drawer, Command Palette. |
| `explorer_inspector.cpp` | Tabbed Inspector (`Code`, `Vars`, `Stack`, `Stdout`) with syntax-tokenized source view. |
| `explorer_media_dock.cpp` | Bottom playback bar (`Play/Pause`, step buttons, speed `-/+`, `Adaptive:On/Off` toggle, seek scrubber). |
| `ui_overlay_arena.cpp` | LeetCode Arena editor and testcase runner UI. |
| `ui_overlay_file_dialog.cpp` | Native/ImGui file picker modals. |
| `shaders/*.slang` | Slang SDF shaders (`node_sdf.slang`, `edge_sdf.slang`, `canvas_bg.slang`) sharing `common.slang` (uniforms + world→clip); compiled to `build/shaders/*.spv` by CMake. |

### 6. Examples, Tests & Model Scripts (`examples/`, `tests/`, `model/`)
| Path | Responsibility |
|------|----------------|
| `examples/` | Sample programs (C, C++, Rust, Go) used by the GUI quick-sample buttons and docs. |
| `tests/fixtures/` | Arena testcase JSON fixtures. |
| `tests/test_runner.cpp` | Test runner entrypoint for `crix-test`. |
| `tests/test_harness_gen.cpp` | Multi-language Arena harness generation tests. |
| `tests/test_topology_inferrer.cpp` | Topology/role label mapping and inference tests. |
| `tests/test_compiler_and_trace.cpp` | Compilation and trace delta tests. |
| `tests/test_anim_engine.cpp` | `AnimationEngine` easing, directional transitions, edge evaluation, swap/comparison layouts, and caller-frame scope continuity tests. |
| `model/` | Offline Python scripts (`train.py`, `eval.py` + `numpy_engine.py`, `export_onnx.py`, `data/`) and trained weights. Not used at runtime. |

---

## Key Code Flows

### How a Step Is Animated
1. `VisualizerApp::run()` advances `m_playbackState` (`current_step`, `animation_progress`, `step_speed_factor`) and calls `m_renderer->updateFrameState(timeSeconds, animation_progress)`.
2. `UIOverlay::ensureSceneCache()` builds/retrieves `VisualScene` via `TraceVisualAdapter::buildVisualScene()`.
3. When the step, hover, selection, or density changes, `AnimationEngine::buildLayout()` computes `BuiltLayout` (`nodes`, `animatedEdges`, `texts`, `pointerOverlays`, `hitboxes`) using `m_prevCenters` / `m_prevSizes` / `m_prevEdges`.
4. During transitions (`animation_progress < 1.0f`), `UIOverlay::ensureSceneCache()` calls `AnimationEngine::evaluateEdges()` and uploads updated edge endpoints via `SceneRenderer::updateEdges()`.
5. `SceneRenderer::render()` draws GPU SDF nodes (`node_sdf.slang`) and edges (`edge_sdf.slang`), followed by `AnimationEngine::renderTextOverlays()` for synchronized ImGui text and pointer labels.

### How Mid-Run Variable Editing Works
1. In `ui_overlay_explorer.cpp`, clicking a primitive variable in **Variables Island** opens an inline editor; clicking `Apply` populates `m_pendingMidRunEdit` (`step_index`, `var_name`, `new_value`).
2. `VisualizerApp::run()` consumes it via `consumeRequestedMidRunEdit()`, stores it in `m_activeOverrides`, sets `m_restoreStepAfterLoad = edit.step_index`, and calls `startExplorerLoadAsync()`.
3. `runtime_analyze_dap()` steps through the program and `apply_mid_run_overrides()`, at the override's `step_index`, sends `dap::EvaluateRequest` (`var = new_value`) before continuing execution.
4. Once the new trace finishes loading, `VisualizerApp` restores `current_step` to `m_restoreStepAfterLoad`.
