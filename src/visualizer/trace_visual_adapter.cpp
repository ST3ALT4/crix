#include "visualizer/trace_visual_adapter.h"
#include <algorithm>
#include <unordered_map>

namespace {

constexpr size_t MAX_COMPANIONS = 15;   // far more than an answer has: a guard, not a choice

bool is_cell_layout(Layout l) {
  return l == Layout::ARRAY || l == Layout::STACK || l == Layout::QUEUE || l == Layout::MAP_SET ||
         l == Layout::HEAP;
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
    node.label = entries ? g.label : "[" + std::to_string(i) + "]";
    node.value = g.label;
    if (scene.graph.layout == Layout::STACK || scene.graph.layout == Layout::QUEUE) node.label = g.label;
    auto it = prev.find(i);
    if (it != prev.end()) {
      node.is_mutated = true;
      node.prev_value = it->second;
    }
    scene.nodes.push_back(std::move(node));
    for (const auto &lbl : g.pointer_labels) scene.pointers.push_back({lbl, static_cast<int64_t>(i)});
  }
}

VisualNode single_node(const std::string &varName, const RuntimeValue &val, bool mutated) {
  VisualNode node;
  node.label = varName;
  node.is_mutated = mutated;
  if (val.kind == ValueKind::STRUCT) {
    for (const auto &f : val.fields) node.properties.push_back({f.first, f.second.to_string(), mutated});
  } else {
    node.value = val.kind == ValueKind::POINTER && !val.raw_value.empty() ? val.raw_value : val.to_string();
  }
  return node;
}

VisualScene structure_scene(const StepRecord &step, const RenderPlan &plan, int index) {
  VisualScene scene;
  const auto &[name, val] = step.variables[static_cast<size_t>(index)];
  scene.title = name;
  scene.type_name = val.type_name;
  scene.is_empty = false;
  scene.graph = build_structure_graph(step, plan, index, true);
  const auto &mods = step.delta.modified_vars;
  const bool mutated = std::find(mods.begin(), mods.end(), name) != mods.end();
  if (is_cell_layout(scene.graph.layout)) build_cells(scene, step, name);
  else scene.nodes.push_back(single_node(name, val, mutated));   // the graph layouts draw scene.graph
  return scene;
}

}  // namespace

VisualScene build_visual_scene(const StepRecord &step, const RenderPlan &plan) {
  VisualScene scene;
  if (step.variables.empty() && step.call_stack.size() <= 1) return scene;

  std::vector<int> structures = plan.structures();
  int main = structures.empty() ? -1 : structures[0];
  if (main >= 0 && static_cast<size_t>(main) < plan.vars.size()) {
    scene = structure_scene(step, plan, main);
    for (int s : structures) {
      if (s == main || scene.companions.size() == MAX_COMPANIONS) continue;
      scene.companions.push_back(structure_scene(step, plan, s));
    }
  } else if (step.call_stack.size() > 1) {   // nothing to draw as a structure: the recursion itself
    scene.is_empty = false;
    scene.title = step.call_stack[0].name;
    scene.recursion = true;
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
    w.is_mutated = std::find(mods.begin(), mods.end(), name) != mods.end();
    scene.watches.push_back(std::move(w));
  }
  if (main < 0 && !scene.recursion && !scene.watches.empty()) {   // only watched values: they are the scene
    for (const auto &w : scene.watches) {
      VisualNode n;
      n.label = w.name;
      n.value = w.value;
      n.is_mutated = w.is_mutated;
      scene.nodes.push_back(std::move(n));
    }
    scene.watches.clear();
  }
  return scene;
}
