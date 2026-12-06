#include "visualizer/trace_visual_adapter.h"
#include "complexity_estimator.h"
#include "runtime/topology_inferrer.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

static int topology_rank_weight(DSATopology t) {
  switch (t) {
    case DSATopology::BINARY_TREE:
    case DSATopology::GENERAL_TREE:
    case DSATopology::GENERAL_GRAPH:  return 95;
    case DSATopology::LINKED_LIST:    return 90;
    case DSATopology::GRID_2D:        return 85;
    case DSATopology::STACK:
    case DSATopology::QUEUE:          return 80;
    case DSATopology::HASH_MAP:       return 75;
    case DSATopology::SEQUENCE_1D:    return 70;
    case DSATopology::RECURSION_TREE: return 50;
    case DSATopology::GENERIC_SCALAR: return 10;
  }
  return 10;
}

// ─────────────────────────────────────────────────────────────────────────────
// buildVisualScene
// ─────────────────────────────────────────────────────────────────────────────

VisualScene
TraceVisualAdapter::buildVisualScene(const StepRecord &step,
                                     const ExecutionTrace &trace,
                                     const std::string &targetVarName,
                                     float animationProgress) {
  (void)animationProgress;
  VisualScene scene;
  scene.is_empty = true;

  if (step.variables.empty()) return scene;

  // ── Resolve target variable via zero-name ML step analysis ────────────────
  StepAnalysisResult step_res = TopologyInferrer::analyze_step(step, trace);

  std::string resolvedName = targetVarName;
  if (resolvedName.empty()) {
    resolvedName = step_res.primary_var;
  }

  const std::pair<std::string, RuntimeValue> *chosen = nullptr;
  if (!resolvedName.empty()) {
    for (const auto &v : step.variables) {
      if (v.first == resolvedName) { chosen = &v; break; }
    }
  }
  if (!chosen && !step.variables.empty()) chosen = &step.variables[0];
  if (!chosen) return scene;

  const std::string  &varName = chosen->first;
  const RuntimeValue &val     = chosen->second;

  scene.title     = varName;
  scene.type_name = val.type_name;
  scene.is_empty  = false;
  scene.graph     = TopologyInferrer::infer(step, trace, resolvedName);

  // ── Complexity hint (computed once per scene from full trace) ─────────────
  ComplexityHint cx = ComplexityEstimator::estimate(trace, varName);
  scene.complexity_hint = cx.big_o;
  scene.graph.complexity_hint = cx.big_o;

  // ── Build modified-vars lookup ────────────────────────────────────────────
  std::unordered_set<std::string> modVars(step.delta.modified_vars.begin(),
                                          step.delta.modified_vars.end());

  // ── Build VisualNodes from chosen variable ────────────────────────────────
  switch (val.kind) {

  case ValueKind::ARRAY: {
    std::unordered_set<size_t> mutatedIndices;
    for (const auto &mut : step.delta.array_mutations) {
      if (mut.variable_name == varName) mutatedIndices.insert(mut.index);
    }

    const size_t count = val.elements.size();
    for (size_t i = 0; i < count; ++i) {
      VisualNode node;
      node.id         = static_cast<int64_t>(i);
      node.label      = "[" + std::to_string(i) + "]";
      node.value      = val.elements[i].to_string();
      node.type       = val.elements[i].type_name;
      node.kind       = VisualNodeKind::ARRAY_CELL;
      node.is_mutated = (mutatedIndices.find(i) != mutatedIndices.end());
      scene.nodes.push_back(std::move(node));
    }

    // Reuse role-filtered cursor/bound labels populated on scene.graph.nodes
    for (size_t i = 0; i < scene.graph.nodes.size() && i < count; ++i) {
      for (const auto &lbl : scene.graph.nodes[i].pointer_labels) {
        VisualPointer ptr;
        ptr.label        = lbl;
        ptr.target_index = static_cast<int64_t>(i);
        scene.pointers.push_back(ptr);
      }
    }
    break;
  }

  case ValueKind::STRUCT: {
    VisualNode node;
    node.id         = 0;
    node.label      = varName;
    node.type       = val.type_name;
    node.kind       = VisualNodeKind::STRUCT_RECORD;
    node.is_mutated = (modVars.find(varName) != modVars.end());
    for (const auto &f : val.fields) {
      VisualProperty prop;
      prop.name      = f.first;
      prop.value     = f.second.to_string();
      prop.type      = f.second.type_name;
      prop.is_mutated = node.is_mutated;
      node.properties.push_back(std::move(prop));
    }
    scene.nodes.push_back(std::move(node));
    break;
  }

  case ValueKind::POINTER: {
    VisualNode node;
    node.id         = 0;
    node.label      = varName;
    node.value      = val.raw_value.empty() ? val.to_string() : val.raw_value;
    node.type       = val.type_name;
    node.kind       = VisualNodeKind::POINTER_LINK;
    node.is_mutated = (modVars.find(varName) != modVars.end());
    scene.nodes.push_back(std::move(node));
    break;
  }

  case ValueKind::PRIMITIVE:
  default: {
    VisualNode node;
    node.id         = 0;
    node.label      = varName;
    node.value      = val.to_string();
    node.type       = val.type_name;
    node.kind       = VisualNodeKind::SCALAR;
    node.is_mutated = (modVars.find(varName) != modVars.end());
    scene.nodes.push_back(std::move(node));
    break;
  }
  }

  return scene;
}

// ─────────────────────────────────────────────────────────────────────────────
// discoverDataStructures
// ─────────────────────────────────────────────────────────────────────────────

std::vector<DataStructureCandidate>
TraceVisualAdapter::discoverDataStructures(const StepRecord &step,
                                           const ExecutionTrace &trace) {
  std::vector<DataStructureCandidate> candidates;
  std::unordered_set<std::string> seen;

  StepAnalysisResult step_res = TopologyInferrer::analyze_step(step, trace);
  std::unordered_map<std::string, VariableRoleResult> role_map;
  for (const auto &vr : step_res.variables) {
    role_map[vr.name] = vr;
  }

  // Helper: build a candidate entry for a variable
  auto makeCand = [&](const std::string &name, const RuntimeValue &val,
                      const std::unordered_map<std::string, std::string> &scopeMap,
                      bool active) -> DataStructureCandidate {
    DataStructureCandidate c;
    c.name             = name;
    c.type             = val.type_name;
    c.is_active_in_step = active;

    auto scIt = scopeMap.find(name);
    if (scIt != scopeMap.end()) c.scope_name = scIt->second;

    if (val.kind == ValueKind::ARRAY) {
      c.kind          = VisualNodeKind::ARRAY_CELL;
      c.element_count = val.elements.size();
    } else if (val.kind == ValueKind::STRUCT) {
      c.kind          = VisualNodeKind::STRUCT_RECORD;
      c.element_count = val.fields.size();
    } else if (val.kind == ValueKind::POINTER) {
      c.kind          = VisualNodeKind::POINTER_LINK;
    } else {
      c.kind          = VisualNodeKind::SCALAR;
    }

    auto rIt = role_map.find(name);
    if (active && rIt != role_map.end()) {
      c.topology = rIt->second.topology;
      c.role     = rIt->second.role;
      int roleBonus = (c.role == VariableRole::PRIMARY_ROOT)       ? 1000
                    : (c.role == VariableRole::TRAVERSAL_CURSOR)   ? 500
                    : (c.role == VariableRole::WINDOW_BOUND)       ? 250
                    : (c.role == VariableRole::INDEX_CURSOR)       ? 200
                                                                   : 0;
      c.score = roleBonus + topology_rank_weight(c.topology) +
                static_cast<int>(std::min<size_t>(c.element_count, 64));
    } else {
      c.topology = (val.kind == ValueKind::ARRAY && !val.elements.empty())
                       ? DSATopology::SEQUENCE_1D
                       : DSATopology::GENERIC_SCALAR;
      c.role     = VariableRole::SCRATCH_OR_ACCUM;
      c.score    = topology_rank_weight(c.topology);
    }
    return c;
  };

  // 1. Active-step variables
  for (const auto &v : step.variables) {
    if (!seen.insert(v.first).second) continue;
    candidates.push_back(makeCand(v.first, v.second, step.var_scope_names, true));
  }

  // 2. Variables from other trace steps (not active, deduplicated)
  for (const auto &s : trace.steps) {
    for (const auto &v : s.variables) {
      if (!seen.insert(v.first).second) continue;
      candidates.push_back(makeCand(v.first, v.second, s.var_scope_names, false));
    }
  }

  // Sort: active & highest ML-derived rank first
  std::stable_sort(candidates.begin(), candidates.end(),
                   [](const DataStructureCandidate &a,
                      const DataStructureCandidate &b) {
                     if (a.is_active_in_step != b.is_active_in_step)
                       return a.is_active_in_step > b.is_active_in_step;
                     return a.score > b.score;
                   });

  return candidates;
}
