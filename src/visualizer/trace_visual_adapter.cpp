#include "visualizer/trace_visual_adapter.h"
#include "common/value_utils.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace {

constexpr size_t MAX_COMPANIONS = 3;

int index_of(const StepRecord &step, const std::string &name) {
  for (size_t i = 0; i < step.variables.size(); ++i)
    if (step.variables[i].first == name) return static_cast<int>(i);
  return -1;
}

bool is_cell_layout(Layout l) {
  return l == Layout::ARRAY || l == Layout::STACK || l == Layout::QUEUE || l == Layout::MAP_SET;
}

// Cells of an array-like structure (arrays, stacks, queues, map entries) from its graph.
void build_cells(VisualScene &scene, const StepRecord &step, const std::string &varName) {
  std::unordered_map<size_t, std::string> prev;
  for (const auto &m : step.delta.array_mutations)
    if (m.variable_name == varName) prev[m.index] = m.prev_value;
  const bool entries = scene.graph.layout == Layout::MAP_SET;
  for (size_t i = 0; i < scene.graph.nodes.size(); ++i) {
    const StructureNode &g = scene.graph.nodes[i];
    VisualNode node;
    node.id = static_cast<int64_t>(i);
    node.label = entries ? g.label : "[" + std::to_string(i) + "]";
    node.value = g.label;
    node.type = g.type;
    node.kind = VisualNodeKind::ARRAY_CELL;
    if (scene.graph.layout == Layout::STACK || scene.graph.layout == Layout::QUEUE) node.label = g.label;
    auto it = prev.find(i);
    if (it != prev.end()) {
      node.is_mutated = true;
      node.prev_value = it->second;
    }
    scene.nodes.push_back(std::move(node));
    for (const auto &lbl : g.pointer_labels) scene.pointers.push_back({lbl, static_cast<int64_t>(i)});
  }

  // Narration: a swap, else the first writes of this step.
  const auto &muts = step.delta.array_mutations;
  if (muts.empty()) return;
  if (is_array_swap(step.delta) && muts[0].variable_name == varName) {
    scene.narration = "Swap " + varName + "[" + std::to_string(muts[0].index) + "] (" + muts[0].prev_value +
                      ") <-> [" + std::to_string(muts[1].index) + "] (" + muts[1].prev_value + ")";
    return;
  }
  std::string narr;
  const size_t shown = std::min<size_t>(muts.size(), 2);
  for (size_t k = 0; k < shown; ++k) {
    if (k) narr += "  |  ";
    narr += muts[k].variable_name + "[" + std::to_string(muts[k].index) + "]: " + muts[k].prev_value + " -> " +
            muts[k].curr_value;
  }
  if (muts.size() > 2) narr += " (+" + std::to_string(muts.size() - 2) + ")";
  scene.narration = std::move(narr);
}

void compare_summary(VisualScene &scene, const std::string &varName) {
  const StructureGraph &g = scene.graph;
  const int64_t n = static_cast<int64_t>(scene.nodes.size());
  if (g.compare_a < 0 || g.compare_b < 0 || g.compare_a >= n || g.compare_b >= n || g.compare_a == g.compare_b) return;
  const std::string &va = scene.nodes[static_cast<size_t>(g.compare_a)].value;
  const std::string &vb = scene.nodes[static_cast<size_t>(g.compare_b)].value;
  scene.compare_summary = "Compare " + varName + "[" + std::to_string(g.compare_a) + "] (" + va + ") " +
                          crix::compare_relation(va, vb) + " [" + std::to_string(g.compare_b) + "] (" + vb + ")";
}

VisualNode single_node(const std::string &varName, const RuntimeValue &val, bool mutated) {
  VisualNode node;
  node.label = varName;
  node.type = val.type_name;
  node.is_mutated = mutated;
  switch (val.kind) {
    case ValueKind::STRUCT:
      node.kind = VisualNodeKind::STRUCT_RECORD;
      for (const auto &f : val.fields) node.properties.push_back({f.first, f.second.to_string(), "", f.second.type_name, mutated});
      break;
    case ValueKind::POINTER:
      node.kind = VisualNodeKind::POINTER_LINK;
      node.value = val.raw_value.empty() ? val.to_string() : val.raw_value;
      break;
    default:
      node.kind = VisualNodeKind::SCALAR;
      node.value = val.to_string();
      break;
  }
  return node;
}

std::string fallback_narration(const StepRecord &step) {
  const auto &mods = step.delta.modified_vars;
  if (!mods.empty()) {
    std::string narr = "Updated ";
    const size_t shown = std::min<size_t>(mods.size(), 3);
    for (size_t i = 0; i < shown; ++i) narr += (i ? ", " : "") + mods[i];
    if (mods.size() > 3) narr += " (+" + std::to_string(mods.size() - 3) + ")";
    return narr;
  }
  return step.function_name.empty() ? "" : step.function_name + "() : line " + std::to_string(step.line);
}

// "from caller()" when the variable is not a local of the innermost frame.
std::string scope_source(const StepRecord &step, const std::string &name) {
  if (step.call_stack.size() < 2) return "";
  for (const auto &v : step.call_stack[0].variables)
    if (v.first == name) return "";
  for (size_t fi = 1; fi < step.call_stack.size(); ++fi)
    for (const auto &v : step.call_stack[fi].variables)
      if (v.first == name) return "from " + step.call_stack[fi].name + "()";
  return "";
}

VisualScene structure_scene(const StepRecord &step, const RenderPlan &plan, int index, bool follow_markers) {
  VisualScene scene;
  const auto &[name, val] = step.variables[static_cast<size_t>(index)];
  scene.title = name;
  scene.type_name = val.type_name;
  scene.is_empty = false;
  scene.scope_source = scope_source(step, name);
  scene.graph = build_structure_graph(step, plan, index, follow_markers);
  const auto &mods = step.delta.modified_vars;
  const bool mutated = std::find(mods.begin(), mods.end(), name) != mods.end();
  if (is_cell_layout(scene.graph.layout) || scene.graph.layout == Layout::HEAP) {
    build_cells(scene, step, name);
    compare_summary(scene, name);
  } else if (scene.graph.layout == Layout::SCALAR || scene.graph.nodes.empty()) {
    scene.nodes.push_back(single_node(name, val, mutated));
  } else {
    // graph layouts draw scene.graph; one record keeps the scene non-empty for the inspector
    scene.nodes.push_back(single_node(name, val, mutated));
  }
  return scene;
}

}  // namespace

VisualScene TraceVisualAdapter::buildVisualScene(const StepRecord &step, const RenderPlan &plan,
                                                 const std::string &pinned, bool follow_markers) {
  VisualScene scene;
  if (step.variables.empty() && step.call_stack.size() <= 1) return scene;

  std::vector<int> structures = plan.structures();
  int main = pinned.empty() ? (structures.empty() ? -1 : structures[0]) : index_of(step, pinned);
  if (main >= 0 && static_cast<size_t>(main) < plan.vars.size()) {
    scene = structure_scene(step, plan, main, follow_markers);
    for (int s : structures) {
      if (s == main || scene.companions.size() == MAX_COMPANIONS) continue;
      scene.companions.push_back(structure_scene(step, plan, s, follow_markers));
    }
  } else if (step.call_stack.size() > 1) {   // nothing to draw as a structure: the recursion itself
    scene.is_empty = false;
    scene.title = step.call_stack[0].name;
    scene.graph = build_recursion_graph(step);
    scene.nodes.push_back(single_node(scene.title, RuntimeValue{}, false));
  } else {
    scene.is_empty = false;
    scene.title = step.function_name;
  }

  const auto &mods = step.delta.modified_vars;
  for (size_t i = 0; i < plan.vars.size() && i < step.variables.size(); ++i) {
    const VarPlan &vp = plan.vars[i];
    const bool marker_shown = is_marker(vp.display) && vp.target >= 0 &&
                              (vp.target == main || std::any_of(structures.begin(), structures.end(),
                                                                [&](int s) { return s == vp.target; }));
    if (static_cast<int>(i) == main || vp.display == Display::STRUCTURE || vp.display == Display::HIDE || marker_shown)
      continue;
    const auto &[name, val] = step.variables[i];
    VisualProperty w;
    w.name = name;
    w.value = val.to_string();
    w.type = val.type_name;
    w.is_mutated = std::find(mods.begin(), mods.end(), name) != mods.end();
    scene.watches.push_back(std::move(w));
  }
  if (scene.nodes.empty() && !scene.watches.empty()) {   // only watched values: they are the scene
    for (const auto &w : scene.watches) {
      VisualNode n;
      n.label = w.name;
      n.value = w.value;
      n.type = w.type;
      n.is_mutated = w.is_mutated;
      n.id = static_cast<int64_t>(scene.nodes.size());
      scene.nodes.push_back(std::move(n));
    }
    scene.watches.clear();
  }
  if (scene.narration.empty()) scene.narration = fallback_narration(step);
  return scene;
}

std::vector<DataStructureCandidate> TraceVisualAdapter::discoverDataStructures(const StepRecord &step,
                                                                               const RenderPlan &plan,
                                                                               const ExecutionTrace &trace) {
  std::vector<DataStructureCandidate> out;
  std::unordered_set<std::string> seen;
  auto make = [](const std::string &name, const RuntimeValue &val,
                 const std::unordered_map<std::string, std::string> &scopes, bool active) {
    DataStructureCandidate c;
    c.name = name;
    c.type = val.type_name;
    c.is_active_in_step = active;
    auto it = scopes.find(name);
    if (it != scopes.end()) c.scope_name = it->second;
    switch (val.kind) {
      case ValueKind::ARRAY: c.kind = VisualNodeKind::ARRAY_CELL; c.element_count = val.elements.size(); break;
      case ValueKind::STRUCT: c.kind = VisualNodeKind::STRUCT_RECORD; c.element_count = val.fields.size(); break;
      case ValueKind::POINTER: c.kind = VisualNodeKind::POINTER_LINK; break;
      default: c.kind = VisualNodeKind::SCALAR; break;
    }
    return c;
  };
  for (size_t i = 0; i < step.variables.size(); ++i) {
    const auto &[name, val] = step.variables[i];
    if (!seen.insert(name).second) continue;
    DataStructureCandidate c = make(name, val, step.var_scope_names, true);
    if (i < plan.vars.size()) {
      c.layout = plan.vars[i].layout;
      c.display = plan.vars[i].display;
      c.score = plan.vars[i].primary_score;
    }
    out.push_back(std::move(c));
  }
  for (const auto &s : trace.steps)
    for (const auto &v : s.variables)
      if (seen.insert(v.first).second) out.push_back(make(v.first, v.second, s.var_scope_names, false));

  auto rank = [](const DataStructureCandidate &c) {
    switch (c.display) {
      case Display::STRUCTURE: return 0;
      case Display::NODE_MARKER:
      case Display::INDEX_MARKER:
      case Display::RANGE_BOUND: return 1;
      case Display::WATCH: return 2;
      case Display::HIDE: return 3;
    }
    return 3;
  };
  std::stable_sort(out.begin(), out.end(), [&](const DataStructureCandidate &a, const DataStructureCandidate &b) {
    if (a.is_active_in_step != b.is_active_in_step) return a.is_active_in_step;
    if (rank(a) != rank(b)) return rank(a) < rank(b);
    return a.score > b.score;
  });
  return out;
}
