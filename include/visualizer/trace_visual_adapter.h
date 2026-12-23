#ifndef TRACE_VISUAL_ADAPTER_H
#define TRACE_VISUAL_ADAPTER_H

#include "common/trace_model.h"
#include "model/render_plan.h"
#include "visualizer/visual_model.h"
#include <string>
#include <vector>

// Render plan + step record -> VisualScene. Every drawing decision (what is a
// structure, how it is laid out, which variables mark which cells or nodes,
// what is watched or hidden) comes from the plan; nothing here reads names.
class TraceVisualAdapter {
public:
  // `follow_markers`: see build_structure_graph().
  static VisualScene buildVisualScene(const StepRecord &step, const RenderPlan &plan, bool follow_markers = false);
};

#endif // TRACE_VISUAL_ADAPTER_H
