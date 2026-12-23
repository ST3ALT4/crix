#ifndef TRACE_VISUAL_ADAPTER_H
#define TRACE_VISUAL_ADAPTER_H

#include "common/trace_model.h"
#include "model/render_plan.h"
#include "visualizer/visual_model.h"
#include <string>
#include <vector>

// A variable the user can pin as the scene's main structure.
struct DataStructureCandidate {
  std::string name;
  std::string type;
  std::string scope_name;
  VisualNodeKind kind = VisualNodeKind::SCALAR;
  Layout layout = Layout::SCALAR;
  Display display = Display::WATCH;
  float score = 0.0f;     // the plan's primary score
  size_t element_count = 0;
  bool is_active_in_step = false;
};

// Render plan + step record -> VisualScene. Every drawing decision (what is a
// structure, how it is laid out, which variables mark which cells or nodes,
// what is watched or hidden) comes from the plan; nothing here reads names.
class TraceVisualAdapter {
public:
  // `pinned` overrides the plan's primary structure (drawn with its planned
  // layout, or as a plain value when the plan does not draw it as one).
  // `follow_markers`: see build_structure_graph().
  static VisualScene buildVisualScene(const StepRecord &step, const RenderPlan &plan,
                                      const std::string &pinned = "", bool follow_markers = false);

  // The step's variables, structures first (by primary score), then markers
  // and watches; variables of other steps follow as inactive entries.
  static std::vector<DataStructureCandidate> discoverDataStructures(const StepRecord &step, const RenderPlan &plan,
                                                                    const ExecutionTrace &trace);
};

#endif // TRACE_VISUAL_ADAPTER_H
