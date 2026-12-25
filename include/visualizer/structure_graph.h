#ifndef CRIX_STRUCTURE_GRAPH_H
#define CRIX_STRUCTURE_GRAPH_H

// The drawable graph of one STRUCTURE variable at one step, shaped by the
// render plan: its layout decides how the value is read (cells, linked nodes,
// a heap's implicit tree, ...) and the markers that target it become pointer
// badges, cursors and range windows.

#include "common/trace_model.h"
#include "model/render_plan.h"

#include <cstdint>
#include <string>
#include <vector>

struct StructureNode {
  std::string id;            // memory address, index or path
  std::string label;         // display value
  std::string type;
  bool is_mutated = false;
  std::vector<std::string> pointer_labels;   // markers pointing at this node
  bool marker_only = false;                  // only a marker leads here (follow_markers)
};

struct StructureEdge {
  std::string from_id;
  std::string to_id;
  std::string label;         // "next", "left", "right", "[2]", ...
  bool is_mutated = false;
};

struct StructureGraph {
  Layout layout = Layout::SCALAR;
  std::string description;
  std::vector<StructureNode> nodes;
  std::vector<StructureEdge> edges;

  int grid_rows = 0;
  int grid_cols = 0;
  int64_t window_start = -1; // RANGE_BOUND markers: [min, max]
  int64_t window_end = -1;
  std::string window_low;   // the bound variable that is lower, "" when they are equal
  int64_t focus_index = -1;  // most recently moved INDEX_MARKER
  int64_t compare_a = -1;    // two cells compared / swapped this step
  int64_t compare_b = -1;
  int64_t focus_row = -1;    // GRID: cell addressed by two INDEX_MARKERs
  int64_t focus_col = -1;
  std::vector<std::pair<std::string, int64_t>> grid_markers;   // GRID: all its markers with a number, in the debugger's order
};

// Graph of step.variables[var_index] drawn as plan.vars[var_index].layout.
// `follow_markers`: linked structures also have the nodes only their markers
// reach, such as the rest of a list whose head was cut off.
StructureGraph build_structure_graph(const StepRecord &step, const RenderPlan &plan, int var_index,
                                     bool follow_markers = false);

#endif  // CRIX_STRUCTURE_GRAPH_H
