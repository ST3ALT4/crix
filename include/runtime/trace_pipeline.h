#ifndef CRIX_TRACE_PIPELINE_H
#define CRIX_TRACE_PIPELINE_H

#include "common/trace_model.h"
#include "runtime/runtime_analyze.h"
#include "static/lsp_analyzer.h"

#include <functional>
#include <string>
#include <vector>

// End-to-end tracing of one source file:
//   LSP symbols (optional, non-fatal) -> compile -> DAP step trace -> annotate.
struct TracePipelineConfig {
  std::string source_path;
  std::string adapter_path;   // empty = auto-detect from source extension
  std::string lsp_server_cmd; // empty = auto-detect from source extension
  size_t max_steps = 1000;
  std::vector<std::string> prog_args;
  std::vector<MidRunOverride> mid_run_overrides;
  // Reused instead of running the language server when non-empty.
  SymbolList precomputed_symbols;
  bool verbose = false;
};

enum class TracePipelineStage { LSP, COMPILE, TRACE };

struct TracePipelineResult {
  enum class Failure { NONE, COMPILE, TRACE };

  Failure failure = Failure::NONE;
  std::string error_message;
  ExecutionTrace trace;
  SymbolList symbols;

  bool success() const { return failure == Failure::NONE; }
  // Short human-readable LSP status, e.g. "12 symbols" / "no symbols".
  std::string lsp_status() const;
};

TracePipelineResult run_trace_pipeline(
    const TracePipelineConfig &cfg,
    const std::function<void(TracePipelineStage)> &on_stage = {});

#endif // CRIX_TRACE_PIPELINE_H
