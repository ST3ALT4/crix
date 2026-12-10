#ifndef TOPOLOGY_INFERRER_H
#define TOPOLOGY_INFERRER_H

#include "runtime/topology_detector.h"
#include "common/trace_model.h"
#include <string>

class TopologyInferrer {
public:
  // Initializes the inferrer. `onnx_root_dir/<lang>/` is reserved for ONNX models
  // (only used when built with CRIX_HAS_ONNX).
  static void init(const std::string& onnx_root_dir = "model/onnx",
                   const std::string& lang = "general",
                   bool verbose = false);

  // Switch active language model (e.g. "python", "go", "java", "cpp", "general").
  static void set_language(const std::string& lang);

  // Infer topology for targetVarName at step (or auto-select primary variable when empty).
  // `precomputed` may pass an analyze_step() result for this exact step to avoid recomputation.
  static TopologyGraph infer(const StepRecord &step,
                             const ExecutionTrace &trace,
                             const std::string &targetVarName,
                             const StepAnalysisResult *precomputed = nullptr);

  // Batch-analyze every variable in `step` (zero-name primary selection + role classification).
  static StepAnalysisResult analyze_step(const StepRecord &step,
                                         const ExecutionTrace &trace);

  // Release cached inference state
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
  static bool s_initialized;
  static std::string s_onnx_root;
  static std::string s_active_lang;
};

#endif // TOPOLOGY_INFERRER_H
