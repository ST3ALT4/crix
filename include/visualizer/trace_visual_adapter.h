#ifndef TRACE_VISUAL_ADAPTER_H
#define TRACE_VISUAL_ADAPTER_H

#include "common/trace_model.h"
#include "visualizer/visual_model.h"
#include "runtime/topology_detector.h"
#include <string>
#include <vector>

// Metadata for a data structure candidate discoverable in the active execution step
struct DataStructureCandidate {
  std::string name;
  std::string type;
  std::string scope_name;
  VisualNodeKind kind;
  DSATopology topology = DSATopology::GENERIC_SCALAR; // inferred topology
  VariableRole role = VariableRole::SCRATCH_OR_ACCUM; // inferred role
  int score = 0;          // ML-derived ranking score (higher = better candidate)
  size_t element_count = 0;
  bool is_active_in_step = false;
};

// Bridge adapter: translates CRIX-specific execution step records into generic VisualScenes
class TraceVisualAdapter {
public:
  // Convert a CRIX StepRecord into an independent, modular VisualScene.
  // Uses TopologyInferrer (TopologyMLP + RoleMLP) for zero-name primary selection.
  // `analysis` may pass a TopologyInferrer::analyze_step() result for `step`.
  static VisualScene buildVisualScene(const StepRecord &step,
                                      const ExecutionTrace &trace,
                                      const std::string &targetVarName,
                                      const StepAnalysisResult *analysis = nullptr);

  // Discover all variables / data structures available in the current step,
  // sorted by ML-inferred role and topology priority (zero hardcoded names).
  static std::vector<DataStructureCandidate>
  discoverDataStructures(const StepRecord &step, const ExecutionTrace &trace,
                         const StepAnalysisResult *analysis = nullptr);
};

#endif // TRACE_VISUAL_ADAPTER_H
