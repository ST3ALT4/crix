#include "visualizer/trace_visual_adapter.h"
#include "common/value_utils.h"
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

namespace {

using NamedValue = std::pair<std::string, RuntimeValue>;

// The variable a scene is built around, possibly found in a caller frame.
struct SceneTarget {
  const NamedValue *var = nullptr;
  const StepRecord *step = nullptr; // step whose variables contain `var`
  std::string resolved_name;        // name passed to topology inference
  std::string scope_source;         // "from caller()" when found in a caller frame
};

// Picks the scene variable: the pinned target, else the inferred primary, else the
// first variable. Falls back to caller frames to keep a data structure in view
// while stepping through helpers. `callerStorage` backs `step` for caller frames.
SceneTarget resolve_target(const StepRecord &step, const std::string &targetVarName,
                           const std::string &primaryVar, StepRecord &callerStorage) {
  SceneTarget t;
  t.step = &step;
  t.resolved_name = targetVarName.empty() ? primaryVar : targetVarName;

  if (!t.resolved_name.empty()) {
    for (const auto &v : step.variables) {
      if (v.first == t.resolved_name) { t.var = &v; break; }
    }
  }
  if (!t.var && !step.variables.empty() && targetVarName.empty()) {
    t.var = &step.variables[0];
  }

  // Scope continuity: if pinned targetVarName isn't in top frame, OR if top frame
  // only has a scalar/pointer while a caller frame holds a structured DS, look up caller frames.
  bool needCallerFallback = (!targetVarName.empty() && !t.var) ||
                            (targetVarName.empty() && step.call_stack.size() > 1 &&
                             (!t.var || (t.var->second.kind != ValueKind::ARRAY &&
                                         t.var->second.kind != ValueKind::STRUCT)));
  if (needCallerFallback && step.call_stack.size() > 1) {
    for (size_t fi = 1; fi < step.call_stack.size(); ++fi) {
      const auto &fr = step.call_stack[fi];
      for (const auto &v : fr.variables) {
        bool match = !targetVarName.empty()
                         ? (v.first == targetVarName)
                         : (v.second.kind == ValueKind::ARRAY || v.second.kind == ValueKind::STRUCT);
        if (match) {
          callerStorage = step;
          callerStorage.variables = fr.variables;
          callerStorage.function_name = fr.name;
          t.step = &callerStorage;
          t.resolved_name = v.first;
          for (const auto &cv : callerStorage.variables) {
            if (cv.first == t.resolved_name) { t.var = &cv; break; }
          }
          t.scope_source = "from " + fr.name + "()";
          break;
        }
      }
      if (!t.scope_source.empty()) break;
    }
  }

  if (!t.var && !step.variables.empty()) t.var = &step.variables[0];
  return t;
}

// Array cells, swap/mutation narration, comparison summary and cursor pointers.
void build_array_scene(VisualScene &scene, const StepRecord &step,
                       const std::string &varName, const RuntimeValue &val) {
  std::unordered_map<size_t, std::string> mutatedPrev;
  for (const auto &mut : step.delta.array_mutations) {
    if (mut.variable_name == varName) mutatedPrev[mut.index] = mut.prev_value;
  }

  const size_t count = val.elements.size();
  for (size_t i = 0; i < count; ++i) {
    VisualNode node;
    node.id         = static_cast<int64_t>(i);
    node.label      = "[" + std::to_string(i) + "]";
    node.value      = val.elements[i].to_string();
    node.type       = val.elements[i].type_name;
    node.kind       = VisualNodeKind::ARRAY_CELL;
    auto mIt = mutatedPrev.find(i);
    if (mIt != mutatedPrev.end()) {
      node.is_mutated = true;
      node.prev_value = mIt->second;
    }
    scene.nodes.push_back(std::move(node));
  }

  // Build concise narration & comparison summary for array operations
  bool isSwap = false;
  if (!step.delta.array_mutations.empty()) {
    const auto &muts = step.delta.array_mutations;
    if (is_array_swap(step.delta) && muts[0].variable_name == varName) {
      isSwap = true;
      scene.narration = "Swap " + varName + "[" + std::to_string(muts[0].index) + "] (" +
                        muts[0].prev_value + ") <-> [" + std::to_string(muts[1].index) +
                        "] (" + muts[1].prev_value + ")";
    } else {
      std::string narr;
      size_t shown = std::min<size_t>(muts.size(), 2);
      for (size_t k = 0; k < shown; ++k) {
        if (k > 0) narr += "  |  ";
        narr += muts[k].variable_name + "[" + std::to_string(muts[k].index) + "]: " +
                muts[k].prev_value + " -> " + muts[k].curr_value;
      }
      if (muts.size() > 2) narr += " (+" + std::to_string(muts.size() - 2) + ")";
      scene.narration = std::move(narr);
    }
  }

  const TopologyGraph &g = scene.graph;
  if (!isSwap && g.compare_a >= 0 && g.compare_b >= 0 &&
      static_cast<size_t>(g.compare_a) < count &&
      static_cast<size_t>(g.compare_b) < count &&
      g.compare_a != g.compare_b) {
    size_t ia = static_cast<size_t>(g.compare_a);
    size_t ib = static_cast<size_t>(g.compare_b);
    const std::string &va = scene.nodes[ia].value;
    const std::string &vb = scene.nodes[ib].value;
    scene.compare_summary = "Compare " + varName + "[" + std::to_string(ia) + "] (" + va + ") " +
                            crix::compare_relation(va, vb) + " [" + std::to_string(ib) + "] (" + vb + ")";
  } else if (g.window_start != -1 && g.focus_index >= 0 &&
             static_cast<size_t>(g.focus_index) < count) {
    size_t mid = static_cast<size_t>(g.focus_index);
    const std::string &vm = scene.nodes[mid].value;
    for (const auto &v : step.variables) {
      if (v.first == "target" || v.first == "key" || v.first == "val" ||
          v.first == "x" || v.first == "k") {
        std::string vt = v.second.to_string();
        scene.compare_summary = "Compare " + varName + "[" + std::to_string(mid) + "] (" + vm +
                                ") " + crix::compare_relation(vm, vt) + " " + v.first + " (" + vt + ")";
        break;
      }
    }
  }

  // Reuse role-filtered cursor/bound labels populated on scene.graph.nodes
  for (size_t i = 0; i < g.nodes.size() && i < count; ++i) {
    for (const auto &lbl : g.nodes[i].pointer_labels) {
      VisualPointer ptr;
      ptr.label        = lbl;
      ptr.target_index = static_cast<int64_t>(i);
      scene.pointers.push_back(ptr);
    }
  }
}

// One node for a struct, pointer or scalar variable.
VisualNode build_single_node(const std::string &varName, const RuntimeValue &val, bool mutated) {
  VisualNode node;
  node.id         = 0;
  node.label      = varName;
  node.type       = val.type_name;
  node.is_mutated = mutated;
  switch (val.kind) {
    case ValueKind::STRUCT:
      node.kind = VisualNodeKind::STRUCT_RECORD;
      for (const auto &f : val.fields) {
        VisualProperty prop;
        prop.name       = f.first;
        prop.value      = f.second.to_string();
        prop.type       = f.second.type_name;
        prop.is_mutated = mutated;
        node.properties.push_back(std::move(prop));
      }
      break;
    case ValueKind::POINTER:
      node.kind  = VisualNodeKind::POINTER_LINK;
      node.value = val.raw_value.empty() ? val.to_string() : val.raw_value;
      break;
    default:
      node.kind  = VisualNodeKind::SCALAR;
      node.value = val.to_string();
      break;
  }
  return node;
}

// "Updated a, b, c (+N)" or "fn() : line L" when nothing more specific applies.
std::string fallback_narration(const StepRecord &step) {
  const auto &mods = step.delta.modified_vars;
  if (!mods.empty()) {
    std::string narr = "Updated ";
    size_t shown = std::min<size_t>(mods.size(), 3);
    for (size_t i = 0; i < shown; ++i) {
      if (i > 0) narr += ", ";
      narr += mods[i];
    }
    if (mods.size() > 3) narr += " (+" + std::to_string(mods.size() - 3) + ")";
    return narr;
  }
  if (!step.function_name.empty()) {
    return step.function_name + "() : line " + std::to_string(step.line);
  }
  return "";
}

} // namespace

VisualScene
TraceVisualAdapter::buildVisualScene(const StepRecord &step,
                                     const ExecutionTrace &trace,
                                     const std::string &targetVarName,
                                     const StepAnalysisResult *analysis) {
  VisualScene scene;
  scene.is_empty = true;

  if (step.variables.empty() && step.call_stack.size() <= 1) return scene;

  // ── Resolve target variable via zero-name ML step analysis ────────────────
  StepAnalysisResult local_res;
  if (!analysis) local_res = TopologyInferrer::analyze_step(step, trace);
  const StepAnalysisResult &step_res = analysis ? *analysis : local_res;

  StepRecord callerStorage;
  SceneTarget target = resolve_target(step, targetVarName, step_res.primary_var, callerStorage);
  scene.scope_source = target.scope_source;
  if (!target.var) return scene;

  const std::string  &varName = target.var->first;
  const RuntimeValue &val     = target.var->second;

  scene.title     = varName;
  scene.type_name = val.type_name;
  scene.is_empty  = false;
  scene.graph     = TopologyInferrer::infer(*target.step, trace, target.resolved_name,
                                            target.step == &step ? &step_res : nullptr);

  if (val.kind == ValueKind::ARRAY) {
    build_array_scene(scene, step, varName, val);
  } else {
    const auto &mods = step.delta.modified_vars;
    bool mutated = std::find(mods.begin(), mods.end(), varName) != mods.end();
    scene.nodes.push_back(build_single_node(varName, val, mutated));
  }

  if (scene.narration.empty()) scene.narration = fallback_narration(step);
  return scene;
}

// ─────────────────────────────────────────────────────────────────────────────
// discoverDataStructures
// ─────────────────────────────────────────────────────────────────────────────

std::vector<DataStructureCandidate>
TraceVisualAdapter::discoverDataStructures(const StepRecord &step,
                                           const ExecutionTrace &trace,
                                           const StepAnalysisResult *analysis) {
  std::vector<DataStructureCandidate> candidates;
  std::unordered_set<std::string> seen;

  StepAnalysisResult local_res;
  if (!analysis) local_res = TopologyInferrer::analyze_step(step, trace);
  const StepAnalysisResult &step_res = analysis ? *analysis : local_res;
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
