#ifndef CRIX_TRACE_PIPELINE_H
#define CRIX_TRACE_PIPELINE_H

#include "common/trace_model.h"
#include "model/plan_model.h"
#include "runtime/runtime_analyze.h"
#include "static/program_graph.h"

#include <functional>
#include <string>
#include <vector>

// End-to-end run of one source file:
//   program graph (live language server) -> compile -> DAP step trace
//   -> facts -> render-plan model.
// Without a loaded model nothing is traced: there is no rule-based fallback.
struct TracePipelineConfig {
  std::string source_path;
  std::string adapter_path;   // empty = auto-detect from source extension
  std::string lsp_server_cmd; // empty = auto-detect from source extension
  size_t max_steps = 1000;
  std::vector<std::string> prog_args;
  std::vector<MidRunOverride> mid_run_overrides;
  // Reused instead of running the language server when non-empty and of this source.
  ProgramGraph precomputed_graph;
  // The render-plan model. Required unless skip_plan.
  const PlanModel *model = nullptr;
  // Trace only (crix-features dumps model inputs; it needs no model).
  bool skip_plan = false;
  bool verbose = false;
};

enum class TracePipelineStage { LSP, COMPILE, TRACE, PLAN };

struct TracePipelineResult {
  enum class Failure { NONE, MODEL, COMPILE, TRACE };

  Failure failure = Failure::NONE;
  std::string error_message;
  ExecutionTrace trace;
  ProgramGraph program_graph;
  std::vector<facts::StepFacts> step_facts;
  std::vector<FunctionPlan> function_plans;
  std::vector<RenderPlan> plans;   // one per trace step, looked up from function_plans

  bool success() const { return failure == Failure::NONE; }
  // Short human-readable language-server status, e.g. "12 symbols" / "no symbols".
  std::string lsp_status() const;
};

TracePipelineResult run_trace_pipeline(
    const TracePipelineConfig &cfg,
    const std::function<void(TracePipelineStage)> &on_stage = {});

#endif // CRIX_TRACE_PIPELINE_H
