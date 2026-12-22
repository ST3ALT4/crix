#ifndef CRIX_RENDER_PLAN_H
#define CRIX_RENDER_PLAN_H

// What to draw. The model decides once per function (FunctionPlan): a variable
// keeps one role for the whole run. A step's RenderPlan looks its variables up
// in the plans of the functions that declare them (model/data/LABELING.md
// defines the labels).

#include <string>
#include <vector>

enum class Layout { SCALAR, ARRAY, GRID, LINKED_LIST, BINARY_TREE, NARY_TREE, GRAPH, STACK, QUEUE, HEAP, MAP_SET };
enum class Display { STRUCTURE, NODE_MARKER, INDEX_MARKER, RANGE_BOUND, WATCH, HIDE };

constexpr int NUM_LAYOUTS = 11;
constexpr int NUM_DISPLAYS = 6;

const char *layout_name(Layout l);
const char *display_name(Display d);
bool is_marker(Display d);   // NODE_MARKER, INDEX_MARKER, RANGE_BOUND: has a target

struct VarPlan {
  std::string name;
  Layout layout = Layout::SCALAR;
  Display display = Display::WATCH;
  int target = -1;               // markers: index into the same plan's vars, -1 = none
  float primary_score = 0.0f;    // logit: how much this is the main structure
  float confidence = 0.0f;       // probability of the chosen display
};

// One function's variables, then its callers' (context: possible targets and primaries).
struct FunctionPlan {
  std::string function;
  std::vector<VarPlan> vars;
  std::vector<bool> own;         // declared by this function
  int primary = -1;              // index of the main STRUCTURE variable, -1 = none
};

struct RenderPlan {
  std::vector<VarPlan> vars;     // one per step variable, same order
  int primary = -1;              // index of the main STRUCTURE variable, -1 = none

  const VarPlan *find(const std::string &name) const {
    for (const auto &v : vars)
      if (v.name == name) return &v;
    return nullptr;
  }
  // STRUCTURE variables, primary first, then by primary score.
  std::vector<int> structures() const;
  // Markers whose target is variable `index`.
  std::vector<int> markers_of(int index) const;
};

#endif  // CRIX_RENDER_PLAN_H
