#include "visualizer/trace_visual_adapter.h"
#include "complexity_estimator.h"
#include "var_scorer.h"
#include "runtime/topology_inferrer.h"
#include <algorithm>
#include <unordered_set>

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

  // ── Resolve target variable ───────────────────────────────────────────────
  // If the caller supplied an explicit name, honour it.  Otherwise use
  // VarScorer to pick the best candidate from the full trace context.
  std::string resolvedName = targetVarName;
  if (resolvedName.empty() || resolvedName == "call_stack") {
    if (resolvedName != "call_stack") {
      resolvedName = VarScorer::best(step, trace);
    }
  }

  const std::pair<std::string, RuntimeValue> *chosen = nullptr;
  if (!resolvedName.empty()) {
    for (const auto &v : step.variables) {
      if (v.first == resolvedName) { chosen = &v; break; }
    }
  }
  // Last-resort fallback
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

    // Extract integer index-like variables as pointers
    for (const auto &v : step.variables) {
      if (v.first == varName) continue;
      if (v.second.kind == ValueKind::PRIMITIVE &&
          (v.second.type_name == "int"      ||
           v.second.type_name == "size_t"   ||
           v.second.type_name == "unsigned int") &&
          v.second.type_name.find('*') == std::string::npos) {
        try {
          int idxVal = std::stoi(v.second.raw_value);
          if (idxVal >= 0 && static_cast<size_t>(idxVal) < count) {
            VisualPointer ptr;
            ptr.label        = v.first;
            ptr.target_index = idxVal;
            scene.pointers.push_back(ptr);
          }
        } catch (...) {}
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
      c.topology      = val.elements.empty() ? DSATopology::GENERIC_SCALAR
                                             : DSATopology::SEQUENCE_1D;
    } else if (val.kind == ValueKind::STRUCT) {
      c.kind     = VisualNodeKind::STRUCT_RECORD;
      c.element_count = val.fields.size();
      c.topology = DSATopology::GENERIC_SCALAR;
    } else if (val.kind == ValueKind::POINTER) {
      c.kind     = VisualNodeKind::POINTER_LINK;
      c.topology = DSATopology::GENERIC_SCALAR;
    } else {
      c.kind     = VisualNodeKind::SCALAR;
      c.topology = DSATopology::GENERIC_SCALAR;
    }
    return c;
  };

  // 1. Active-step variables
  std::vector<VarScore> ranked = VarScorer::rank(step, trace);
  for (const auto &vs : ranked) {
    if (!seen.insert(vs.name).second) continue;
    for (const auto &v : step.variables) {
      if (v.first != vs.name) continue;
      DataStructureCandidate c = makeCand(vs.name, v.second,
                                          step.var_scope_names, true);
      c.score = vs.score;
      candidates.push_back(c);
      break;
    }
  }

  // 2. Any remaining vars in this step not yet seen
  for (const auto &v : step.variables) {
    if (!seen.insert(v.first).second) continue;
    DataStructureCandidate c = makeCand(v.first, v.second,
                                        step.var_scope_names, true);
    candidates.push_back(c);
  }

  // 3. Variables from other trace steps (not active, deduplicated)
  for (const auto &s : trace.steps) {
    for (const auto &v : s.variables) {
      if (!seen.insert(v.first).second) continue;
      DataStructureCandidate c = makeCand(v.first, v.second,
                                          s.var_scope_names, false);
      candidates.push_back(c);
    }
  }

  // Sort: active & highest-score first
  std::stable_sort(candidates.begin(), candidates.end(),
                   [](const DataStructureCandidate &a,
                      const DataStructureCandidate &b) {
                     if (a.is_active_in_step != b.is_active_in_step)
                       return a.is_active_in_step > b.is_active_in_step;
                     return a.score > b.score;
                   });

  return candidates;
}
