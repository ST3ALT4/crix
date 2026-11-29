#ifndef TOPOLOGY_INFERRER_H
#define TOPOLOGY_INFERRER_H

#include "topology_detector.h"
#include "trace_model.h"
#include <string>

class TopologyInferrer {
public:
  // Starts the model sidecar process. Hard-fails (std::exit) if unavailable.
  static void init(const std::string& script_path = "model/infer.py");

  // Infer topology for targetVarName at step. Hard-fails on error.
  static TopologyGraph infer(const StepRecord &step,
                             const ExecutionTrace &trace,
                             const std::string &targetVarName);

  // Terminate sidecar process cleanly
  static void shutdown();

  // Helper to map string label to DSATopology enum
  static DSATopology label_to_topology(const std::string& label);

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
