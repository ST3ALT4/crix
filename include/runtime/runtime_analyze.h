#ifndef RUNTIME_ANALYZE_H
#define RUNTIME_ANALYZE_H

#include <string>
#include <vector>
#include "common/trace_model.h"
#include "static/program_graph.h"

struct MidRunOverride {
  size_t step_index = 0;
  std::string var_name;
  std::string new_value;
};

struct RuntimeConfig {
  std::string adapter_path = "lldb-dap";
  size_t max_steps = 1000;
  bool step_into_user_functions = true;
  std::vector<MidRunOverride> mid_run_overrides;
  // Where C / C++ / Rust locals are declared: before its declaration runs, a
  // local holds garbage and is left out of the trace. Optional.
  const ProgramGraph *graph = nullptr;
};

struct RuntimeResult {
  ExecutionTrace trace;
  bool success = false;
  std::string error_message;
};

RuntimeResult runtime_analyze_dap(
    const std::string& binary_path,
    const std::string& source_file,
    const std::vector<std::string>& prog_args,
    const RuntimeConfig& config = RuntimeConfig{}
);

#endif // RUNTIME_ANALYZE_H
