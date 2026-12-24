#include "runtime/trace_pipeline.h"
#include "common/compiler_helper.h"
#include "common/language.h"
#include "common/value_utils.h"
#include "runtime/rust_values.h"

#include <algorithm>
#include <iostream>

std::string TracePipelineResult::describe_failure() const {
  switch (failure) {
    case Failure::NONE:    return "";
    case Failure::HARNESS: return "Could not set up the answer: " + error_message;
    case Failure::MODEL:   return "Refused: " + error_message;
    case Failure::COMPILE: return "Compilation failed:\n" + error_message;
    case Failure::TRACE:   return "Tracing failed: " + error_message;
  }
  return error_message;
}

namespace {

// Scope column of the visualizer / report: the function that declares each variable.
void annotate_scopes(ExecutionTrace &trace, const ProgramGraph &g) {
  if (g.empty()) return;
  for (auto &step : trace.steps) {
    for (const auto &v : step.variables) {
      const int s = g.resolve(step, v.first);
      if (s < 0) continue;
      const auto &sym = g.symbols[static_cast<size_t>(s)];
      step.var_scope_names[v.first] =
          sym.function >= 0 ? g.symbols[static_cast<size_t>(sym.function)].name : "<global>";
    }
  }
}

// The answer's own steps; the harness around it is of no interest.
void keep_answer_steps(TracePipelineResult &r) {
  auto &steps = r.trace.steps;
  auto inside = [&](const StepRecord &s) {
    return facts::base_function_name(s.function_name) == r.entry_function ||
           std::any_of(s.call_stack.begin(), s.call_stack.end(),
                       [&](const StackFrameInfo &f) { return facts::base_function_name(f.name) == r.entry_function; });
  };
  size_t first = 0, last = steps.size();
  while (first < steps.size() && !inside(steps[first])) ++first;
  if (first == steps.size()) return;
  while (!inside(steps[last - 1])) --last;
  if (last < steps.size()) r.trace.ending = {};   // what the harness did later is not the answer's
  last = std::min(last + 1, steps.size());
  for (size_t i = last; i < steps.size(); ++i)    // printed at last, when buffers are emptied
    steps[last - 1].stdout_chunk += steps[i].stdout_chunk;
  std::string &printed = steps[last - 1].stdout_chunk;
  printed.resize(std::min(printed.size(), printed.find("__CRIX_OUTPUT__:")));   // the harness's own line
  for (size_t i = last - 1; i < steps.size(); ++i)   // the harness keeps it in _result
    for (const auto &v : steps[i].variables)
      if (v.first == "_result") r.answer = v.second;
  auto keep = [&](auto &v) {
    if (v.size() < last) return;
    v.erase(v.begin() + static_cast<std::ptrdiff_t>(last), v.end());
    v.erase(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(first));
  };
  keep(steps);
  keep(r.plans);
  keep(r.step_facts);
  for (size_t i = 0; i < steps.size(); ++i) steps[i].step_number = static_cast<int>(i) + 1;
  r.first_step = first;
}

}  // namespace

TracePipelineResult run_trace_pipeline(
    const TracePipelineConfig &cfg,
    const std::function<void(TracePipelineStage)> &on_stage) {
  auto stage = [&](TracePipelineStage s) {
    if (on_stage) on_stage(s);
  };
  TracePipelineResult out;
  out.source_path = cfg.source_path;
  out.entry_function = cfg.entry_function;
  if (!cfg.skip_plan && (!cfg.model || !cfg.model->loaded())) {
    out.failure = TracePipelineResult::Failure::MODEL;
    out.error_message = "no render-plan model loaded";
    return out;
  }

  // ── 1. Program graph (language server; an empty graph is not fatal) ──────
  stage(TracePipelineStage::LSP);
  ProgramGraphConfig gcfg;
  gcfg.server_cmd = cfg.lsp_server_cmd;
  gcfg.verbose = cfg.verbose;
  out.program_graph = build_program_graph(cfg.source_path, gcfg);
  if (cfg.verbose) std::cerr << "[lsp] " << out.program_graph.symbols.size() << " symbols\n";

  // ── 2. Compile ────────────────────────────────────────────────────────────
  stage(TracePipelineStage::COMPILE);
  const CompiledTarget target = prepare_target(cfg.source_path);
  if (!target.success) {
    out.failure = TracePipelineResult::Failure::COMPILE;
    out.error_message = target.error_message;
    return out;
  }

  // ── 3. DAP trace ──────────────────────────────────────────────────────────
  stage(TracePipelineStage::TRACE);
  RuntimeConfig rcfg;
  rcfg.max_steps = cfg.max_steps;
  rcfg.adapter_path = cfg.adapter_path.empty() ? detect_dap_adapter(cfg.source_path)
                                               : cfg.adapter_path;
  rcfg.mid_run_overrides = cfg.mid_run_overrides;
  rcfg.graph = &out.program_graph;
  RuntimeResult res = runtime_analyze_dap(target.binary_path, cfg.source_path, rcfg);
  if (!res.success) {
    out.failure = TracePipelineResult::Failure::TRACE;
    out.error_message = res.error_message;
    return out;
  }
  out.trace = std::move(res.trace);
  out.edits = std::move(res.edits);
  annotate_scopes(out.trace, out.program_graph);

  // ── 4. Facts + render plan ───────────────────────────────────────────────
  stage(TracePipelineStage::PLAN);
  std::string source;
  crix::read_text_file(cfg.source_path, source);
  out.step_facts = facts::compute_step_facts(
      facts::extract_static(source, crix::language_from_path(cfg.source_path), out.trace), out.trace);
  if (!cfg.skip_plan) {
    out.function_plans = cfg.model->plan_functions(out.trace, out.step_facts);
    out.plans = step_plans(out.trace, out.function_plans);
    prepare_for_display(out.trace);
    if (crix::language_from_path(cfg.source_path) == crix::SourceLanguage::RUST) settle_rust_values(out.trace, source);
  }
  if (!cfg.entry_function.empty()) keep_answer_steps(out);
  return out;
}

TracePipelineResult run_answer(
    const HarnessSpec &answer, TracePipelineConfig cfg,
    const std::function<void(TracePipelineStage)> &on_stage) {
  if (on_stage) on_stage(TracePipelineStage::HARNESS);
  const GeneratedHarness h = generate_harness(answer);
  if (!h.success) {
    TracePipelineResult out;
    out.failure = TracePipelineResult::Failure::HARNESS;
    out.error_message = h.error;
    return out;
  }
  cfg.source_path = h.source_path;
  cfg.entry_function = h.function_name;
  TracePipelineResult out = run_trace_pipeline(cfg, on_stage);
  crix::read_text_file(h.source_path, out.harness);
  return out;
}
