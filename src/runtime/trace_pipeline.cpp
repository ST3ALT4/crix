#include "runtime/trace_pipeline.h"
#include "common/compiler_helper.h"

#include <iostream>

std::string TracePipelineResult::lsp_status() const {
  return program_graph.empty() ? "no symbols" : (std::to_string(program_graph.symbols.size()) + " symbols");
}

namespace {

// Scope column of the explorer / report: the function that declares each variable.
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

}  // namespace

TracePipelineResult run_trace_pipeline(
    const TracePipelineConfig &cfg,
    const std::function<void(TracePipelineStage)> &on_stage) {
  auto stage = [&](TracePipelineStage s) {
    if (on_stage) on_stage(s);
  };
  TracePipelineResult out;
  if (!cfg.skip_plan && (!cfg.model || !cfg.model->loaded())) {
    out.failure = TracePipelineResult::Failure::MODEL;
    out.error_message = "no render-plan model loaded";
    return out;
  }

  // ── 1. Program graph (language server; an empty graph is not fatal) ──────
  stage(TracePipelineStage::LSP);
  if (!cfg.precomputed_graph.empty() && cfg.precomputed_graph.path == cfg.source_path) {
    out.program_graph = cfg.precomputed_graph;
  } else {
    ProgramGraphConfig gcfg;
    gcfg.server_cmd = cfg.lsp_server_cmd;
    gcfg.verbose = cfg.verbose;
    out.program_graph = build_program_graph(cfg.source_path, gcfg);
  }
  if (cfg.verbose) std::cerr << "[lsp] " << out.lsp_status() << "\n";

  // ── 2. Compile ────────────────────────────────────────────────────────────
  stage(TracePipelineStage::COMPILE);
  CompiledTarget target = prepare_target(cfg.source_path);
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
  RuntimeResult res = runtime_analyze_dap(target.binary_path, cfg.source_path, cfg.prog_args, rcfg);
  target.cleanup();
  if (!res.success) {
    out.failure = TracePipelineResult::Failure::TRACE;
    out.error_message = res.error_message;
    return out;
  }
  out.trace = std::move(res.trace);
  annotate_scopes(out.trace, out.program_graph);

  // ── 4. Facts + render plan ───────────────────────────────────────────────
  stage(TracePipelineStage::PLAN);
  PlanInputs in = compute_plan_inputs(out.trace, cfg.source_path, &out.program_graph);
  out.step_facts = std::move(in.step_facts);
  if (!cfg.skip_plan) {
    out.function_plans = cfg.model->plan_functions(out.trace, out.program_graph, out.step_facts);
    out.plans = step_plans(out.trace, out.function_plans);
  }
  return out;
}
