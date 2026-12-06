#ifndef TOPOLOGY_INFERRER_H
#define TOPOLOGY_INFERRER_H

#include "topology_detector.h"
#include "trace_model.h"
#include <string>

class TopologyInferrer {
public:
  // Starts the model sidecar process. Hard-fails (std::exit) if unavailable.
  static void init(const std::string& script_path = "model/infer.py",
                   bool verbose = false);

  // Infer topology for targetVarName at step (or auto-select primary variable when empty).
  static TopologyGraph infer(const StepRecord &step,
                             const ExecutionTrace &trace,
                             const std::string &targetVarName);

  // Batch-analyze every variable in `step` (zero-name primary selection + role classification).
  static StepAnalysisResult analyze_step(const StepRecord &step,
                                         const ExecutionTrace &trace);

  // Terminate sidecar process cleanly
  static void shutdown();

  // Helpers to map string labels to enums
  static DSATopology label_to_topology(const std::string& label);
  static VariableRole label_to_role(const std::string& label);
  static std::string role_to_string(VariableRole role);
  static std::string topology_to_string(DSATopology topo);

  // Helper to serialize feature string from StepRecord and variable
  static std::string serialize_features(const StepRecord &step,
                                        const ExecutionTrace &trace,
                                        const std::string &varName);

private:
  static int s_child_pid;
  static int s_pipe_to_child[2];
  static int s_pipe_from_child[2];
  static bool s_initialized;
};

#endif // TOPOLOGY_INFERRER_H
