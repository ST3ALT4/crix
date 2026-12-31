#ifndef RUNTIME_ANALYZE_H
#define RUNTIME_ANALYZE_H

#include <string>
#include <vector>
#include "common/trace_model.h"
#include "static/program_graph.h"

// A value to put into the running program just before a step's line runs.
struct MidRunOverride {
  size_t step_index = 0;   // of the whole trace
  std::string var_name;    // of the running function: "x", or an element, "nums[2]", "grid[0][1]"
  std::string new_value;   // a literal
};
// What became of it: the values as the debugger read them.
struct MidRunEdit {
  MidRunOverride request;
  bool applied = false;
  std::string before, after;
};
// Letters, digits and [index] only; the value one number, character, string, true, false or null.
bool valid_mid_run_edit(const MidRunOverride &edit);

struct RuntimeConfig {
  std::string adapter_path = "lldb-dap";
  size_t max_steps = 1000;
  std::string stdin_path;   // what the program reads; empty = nothing
  std::vector<MidRunOverride> mid_run_overrides;
  // Where C / C++ / Rust locals are declared: before its declaration runs, a
  // local holds garbage and is left out of the trace. Optional.
  const ProgramGraph *graph = nullptr;
};

struct RuntimeResult {
  ExecutionTrace trace;
  std::vector<MidRunEdit> edits;   // those whose step was reached
  bool success = false;
  std::string error_message;
};

RuntimeResult runtime_analyze_dap(
    const std::string& binary_path,
    const std::string& source_file,
    const RuntimeConfig& config = RuntimeConfig{}
);

#endif // RUNTIME_ANALYZE_H
