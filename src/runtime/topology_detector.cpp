#include "runtime/topology_detector.h"
#include "common/value_utils.h"
#include "runtime/behavior_analyzer.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace {

std::string extract_primitive_payload(
    const std::vector<std::pair<std::string, RuntimeValue>> &fields,
    const std::string &fallback) {
  for (const auto &f : fields) {
    if (f.second.kind == ValueKind::PRIMITIVE) {
      std::string s = f.second.to_string();
      if (!s.empty() && !crix::has_dap_error(s)) {
        return s;
      }
    }
  }
  return fallback;
}

void collect_pointer_aliases(const StepRecord &step,
                             const std::string &addr,
                             const std::string &primary_name,
                             std::vector<std::string> &out_labels) {
  auto add_unique = [&](const std::string &lbl) {
    if (!lbl.empty() &&
        std::find(out_labels.begin(), out_labels.end(), lbl) == out_labels.end()) {
      out_labels.push_back(lbl);
    }
  };
  add_unique(primary_name);
  if (addr.empty() || crix::is_null_address(addr)) return;
  for (const auto &v : step.variables) {
    if (v.second.kind == ValueKind::POINTER || v.second.type_name.find('*') != std::string::npos) {
      if (crix::extract_hex_address(v.second.raw_value) == addr) {
        add_unique(v.first);
      }
    }
  }
}

void extract_binary_tree_recursive(
    const StepRecord &step,
    const std::string &node_id,
    const std::string &node_type,
    const std::string &node_addr,
    const std::vector<std::pair<std::string, RuntimeValue>> &fields,
    TopologyGraph &g,
    std::unordered_set<std::string> &visited,
    const std::string &var_alias = "",
    int depth = 0) {
  if (depth > 20 || visited.count(node_id)) return;
  visited.insert(node_id);

  std::string node_val = extract_primitive_payload(fields, "");

  TopologyNode tnode;
  tnode.id = node_id;
  tnode.type = node_type;
  tnode.label = node_val.empty() ? node_id : node_val;
  collect_pointer_aliases(step, node_addr, var_alias, tnode.pointer_labels);
  g.nodes.push_back(std::move(tnode));

  int branch_slot = 0;
  for (const auto &f : fields) {
    bool is_ptr_field = (f.second.kind == ValueKind::POINTER ||
                         f.second.kind == ValueKind::STRUCT ||
                         f.second.type_name.find('*') != std::string::npos);
    if (!is_ptr_field) continue;

    std::string side = (branch_slot == 0) ? "left" : "right";
    branch_slot++;

    if (!crix::has_dap_error(f.second.raw_value)) {
      std::string addr = crix::extract_hex_address(f.second.raw_value);
      if (!addr.empty() && !crix::is_null_address(addr)) {
        g.edges.push_back({node_id, addr, side, false});
        extract_binary_tree_recursive(step, addr, f.second.type_name, addr, f.second.fields, g, visited, "", depth + 1);
      }
    }

    if (branch_slot >= 2) break;
  }
}

void extract_multi_hop_graph_recursive(
    const StepRecord &step,
    const std::string &node_id,
    const std::string &node_type,
    const std::string &node_addr,
    const std::vector<std::pair<std::string, RuntimeValue>> &fields,
    TopologyGraph &g,
    std::unordered_map<std::string, std::string> &addr_to_node_id,
    std::unordered_set<std::string> &visited_ids,
    const std::string &var_alias,
    int max_branches_per_node,
    const std::string &default_edge_label,
    int depth = 0) {
  if (depth > 64 || visited_ids.count(node_id)) return;
  visited_ids.insert(node_id);
  if (!node_addr.empty() && !crix::is_null_address(node_addr)) {
    addr_to_node_id[node_addr] = node_id;
  }

  std::string node_val = extract_primitive_payload(fields, "");
  TopologyNode tnode;
  tnode.id = node_id;
  tnode.type = node_type;
  tnode.label = node_val.empty() ? node_id : node_val;
  collect_pointer_aliases(step, node_addr, var_alias, tnode.pointer_labels);
  g.nodes.push_back(std::move(tnode));

  int branch_count = 0;
  auto follow_child = [&](const RuntimeValue &child, const std::string &edge_label) {
    if (branch_count >= max_branches_per_node || crix::has_dap_error(child.raw_value)) return;
    std::string next_addr = crix::extract_hex_address(child.raw_value);
    if (next_addr.empty() || crix::is_null_address(next_addr)) return;

    std::string target_id = addr_to_node_id.count(next_addr) ? addr_to_node_id[next_addr] : next_addr;
    g.edges.push_back({node_id, target_id, edge_label, false});
    branch_count++;

    if (!visited_ids.count(target_id)) {
      extract_multi_hop_graph_recursive(
          step, target_id, child.type_name, next_addr, child.fields, g,
          addr_to_node_id, visited_ids, "", max_branches_per_node, default_edge_label, depth + 1);
    }
  };

  for (const auto &f : fields) {
    if (branch_count >= max_branches_per_node) break;
    if (f.second.kind == ValueKind::ARRAY) {
      for (size_t idx = 0; idx < f.second.elements.size(); ++idx) {
        follow_child(f.second.elements[idx], "[" + std::to_string(idx) + "]");
      }
    } else {
      follow_child(f.second, default_edge_label.empty() ? ("edge_" + std::to_string(branch_count)) : default_edge_label);
    }
  }
}

const std::pair<std::string, RuntimeValue> *select_target_variable(
    const StepRecord &step, const std::string &targetVarName) {
  if (!targetVarName.empty()) {
    for (const auto &v : step.variables) {
      if (v.first == targetVarName) return &v;
    }
  }
  for (const auto &v : step.variables) {
    if (v.second.kind == ValueKind::ARRAY && !v.second.elements.empty()) return &v;
  }
  for (const auto &v : step.variables) {
    if (v.second.kind == ValueKind::POINTER || v.second.kind == ValueKind::STRUCT) return &v;
  }
  return step.variables.empty() ? nullptr : &step.variables[0];
}

void build_recursion_tree_graph(const StepRecord &step, TopologyGraph &g) {
  std::string recFunc = step.call_stack.empty() ? "fn" : step.call_stack[0].name;
  g.description = "Recursion Tree (" + recFunc + "(), depth " +
                  std::to_string(step.call_stack.size()) + ")";
  for (size_t i = 0; i < step.call_stack.size(); ++i) {
    const auto &frame = step.call_stack[i];
    TopologyNode node;
    node.id   = std::to_string(i);
    node.type = "Frame " + std::to_string(i);
    std::string summary = frame.name + "()";
    if (!frame.variables.empty()) {
      summary += " [";
      for (size_t vi = 0; vi < frame.variables.size() && vi < 3; ++vi) {
        if (vi > 0) summary += ", ";
        summary += frame.variables[vi].first + "=" + frame.variables[vi].second.to_string();
      }
      summary += "]";
    }
    node.label      = std::move(summary);
    node.is_mutated = (i == 0);
    g.nodes.push_back(std::move(node));
    if (i + 1 < step.call_stack.size()) {
      g.edges.push_back({std::to_string(i + 1), std::to_string(i), "calls", false});
    }
  }
}

void build_grid_2d_graph(const RuntimeValue &val, TopologyGraph &g) {
  g.grid_rows = static_cast<int>(val.elements.size());
  g.grid_cols = val.elements[0].kind == ValueKind::ARRAY
                    ? static_cast<int>(val.elements[0].elements.size())
                    : 1;
  g.description = "2D Grid / Matrix (" + std::to_string(g.grid_rows) + "x" +
                  std::to_string(g.grid_cols) + ")";

  for (int r = 0; r < g.grid_rows; ++r) {
    for (int c = 0; c < g.grid_cols; ++c) {
      TopologyNode node;
      node.id   = std::to_string(r) + "," + std::to_string(c);
      node.type = "[" + std::to_string(r) + "][" + std::to_string(c) + "]";
      node.label = (val.elements[r].kind == ValueKind::ARRAY &&
                    c < static_cast<int>(val.elements[r].elements.size()))
                       ? val.elements[r].elements[c].to_string()
                       : "0";
      g.nodes.push_back(std::move(node));
    }
  }
}

void build_sequence_graph(const StepRecord &step,
                          const std::string &varName,
                          const RuntimeValue &val,
                          DSATopology topology,
                          const std::unordered_map<std::string, VariableRole> &role_by_name,
                          bool has_analysis,
                          TopologyGraph &g) {
  if (topology == DSATopology::STACK) {
    g.description = "Stack (" + varName + ")";
  } else if (topology == DSATopology::QUEUE) {
    g.description = "Queue (" + varName + ")";
  } else {
    g.description = "Sequence (" + std::to_string(val.elements.size()) + " elements)";
  }

  const size_t count = val.elements.size();
  std::unordered_set<size_t> mutatedIdx;
  std::vector<int64_t> mutatedPair;
  for (const auto &mut : step.delta.array_mutations) {
    if (mut.variable_name == varName && mutatedIdx.insert(mut.index).second) {
      mutatedPair.push_back(static_cast<int64_t>(mut.index));
    }
  }
  if (mutatedPair.size() == 2) {
    g.compare_a = mutatedPair[0];
    g.compare_b = mutatedPair[1];
  }

  std::unordered_set<std::string> modVarSet(step.delta.modified_vars.begin(),
                                            step.delta.modified_vars.end());
  std::vector<int64_t> windowVals;
  std::vector<int64_t> cursorVals;
  std::vector<std::pair<int64_t, std::string>> active_cursors;

  for (const auto &v : step.variables) {
    if (v.first == varName || v.second.kind != ValueKind::PRIMITIVE ||
        v.second.type_name.find('*') != std::string::npos) {
      continue;
    }

    VariableRole role = VariableRole::INDEX_CURSOR;
    if (has_analysis) {
      auto rit = role_by_name.find(v.first);
      if (rit == role_by_name.end()) continue;
      role = rit->second;
      if (role != VariableRole::INDEX_CURSOR && role != VariableRole::WINDOW_BOUND) {
        continue;
      }
    }

    int64_t val_num = 0;
    if (crix::parse_strict_int64(v.second.raw_value, val_num) &&
        val_num >= 0 && val_num < static_cast<int64_t>(count)) {
      active_cursors.push_back({val_num, v.first});
      if (role == VariableRole::WINDOW_BOUND) {
        windowVals.push_back(val_num);
      } else {
        cursorVals.push_back(val_num);
        if (g.focus_index == -1 || modVarSet.count(v.first)) {
          g.focus_index = val_num;
        }
      }
    }
  }

  if (windowVals.size() >= 2) {
    g.window_start = *std::min_element(windowVals.begin(), windowVals.end());
    g.window_end   = *std::max_element(windowVals.begin(), windowVals.end());
  }
  if (g.compare_a == -1 && cursorVals.size() >= 2 && cursorVals[0] != cursorVals[1]) {
    g.compare_a = cursorVals[0];
    g.compare_b = cursorVals[1];
  }

  for (size_t idx = 0; idx < count; ++idx) {
    TopologyNode node;
    node.id         = std::to_string(idx);
    node.label      = val.elements[idx].to_string();
    node.type       = "[" + std::to_string(idx) + "]";
    node.is_mutated = (mutatedIdx.count(idx) > 0);
    for (const auto &ac : active_cursors) {
      if (ac.first == static_cast<int64_t>(idx)) {
        node.pointer_labels.push_back(ac.second);
      }
    }
    g.nodes.push_back(std::move(node));
  }
}

} // namespace

TopologyGraph TopologyDetector::buildGraph(const StepRecord &step,
                                           const ExecutionTrace &trace,
                                           const std::string &targetVarName,
                                           DSATopology topology,
                                           const StepAnalysisResult *analysis) {
  (void)trace;
  TopologyGraph g;
  g.topology = topology;

  std::unordered_map<std::string, VariableRole> role_by_name;
  if (analysis) {
    for (const auto &vr : analysis->variables) {
      role_by_name[vr.name] = vr.role;
    }
  }

  if (step.variables.empty() && topology != DSATopology::RECURSION_TREE) {
    return g;
  }

  if (topology == DSATopology::RECURSION_TREE) {
    build_recursion_tree_graph(step, g);
    return g;
  }

  const auto *chosen = select_target_variable(step, targetVarName);
  if (!chosen) return g;

  const std::string &varName = chosen->first;
  const RuntimeValue &val = chosen->second;
  const std::vector<std::pair<std::string, RuntimeValue>> *fields = nullptr;
  if (val.kind == ValueKind::STRUCT) fields = &val.fields;
  else if (val.kind == ValueKind::POINTER && !val.fields.empty()) fields = &val.fields;

  if (topology == DSATopology::GRID_2D && val.kind == ValueKind::ARRAY && !val.elements.empty()) {
    build_grid_2d_graph(val, g);
    return g;
  }

  if (topology == DSATopology::BINARY_TREE) {
    g.description = "Binary Tree / BST (" + varName + ")";
    std::unordered_set<std::string> visited;
    const auto *cur_fields = fields ? fields : &val.fields;
    std::string root_addr = crix::extract_hex_address(val.raw_value);
    extract_binary_tree_recursive(step, varName, val.type_name, root_addr, *cur_fields, g, visited, varName, 0);
    return g;
  }

  if (topology == DSATopology::LINKED_LIST ||
      topology == DSATopology::GENERAL_TREE ||
      topology == DSATopology::GENERAL_GRAPH) {
    g.description = (topology == DSATopology::LINKED_LIST) ? ("Linked List (" + varName + ")")
                  : (topology == DSATopology::GENERAL_TREE) ? ("General Tree (" + varName + ")")
                  : ("Graph (" + varName + ")");

    const auto *cur_fields = fields ? fields : &val.fields;
    std::string root_addr = crix::extract_hex_address(val.raw_value);
    std::unordered_map<std::string, std::string> addr_to_id;
    std::unordered_set<std::string> visited;
    int max_branches = (topology == DSATopology::LINKED_LIST) ? 2 : 16;
    std::string edge_lbl = (topology == DSATopology::LINKED_LIST) ? "link" : "";

    extract_multi_hop_graph_recursive(
        step, varName, val.type_name, root_addr, *cur_fields, g,
        addr_to_id, visited, varName, max_branches, edge_lbl, 0);
    return g;
  }

  if (topology == DSATopology::HASH_MAP) {
    g.description = "Hash Map / Dictionary (" + varName + ")";
    TopologyNode node;
    node.id    = varName;
    node.type  = val.type_name;
    node.label = varName;
    if (fields) {
      for (const auto &f : *fields) {
        node.label += "\n" + f.first + ": " + f.second.to_string();
      }
    }
    g.nodes.push_back(std::move(node));
    return g;
  }

  if (topology == DSATopology::SEQUENCE_1D ||
      topology == DSATopology::STACK ||
      topology == DSATopology::QUEUE) {
    build_sequence_graph(step, varName, val, topology, role_by_name, analysis != nullptr, g);
    return g;
  }

  g.description = "Scalar (" + varName + ")";
  TopologyNode node;
  node.id   = varName;
  node.label = val.to_string();
  node.type = val.type_name;
  node.is_mutated =
      std::find(step.delta.modified_vars.begin(), step.delta.modified_vars.end(), varName) !=
      step.delta.modified_vars.end();
  g.nodes.push_back(std::move(node));
  return g;
}

TopologyGraph TopologyDetector::discover(const StepRecord &step,
                                         const ExecutionTrace &trace,
                                         const std::string &targetVarName) {
  if (step.variables.empty()) {
    TopologyGraph g;
    g.topology = DSATopology::GENERIC_SCALAR;
    return g;
  }

  std::string varName = targetVarName.empty() ? step.variables[0].first : targetVarName;
  BehavioralProfile prof = BehaviorAnalyzer::analyze(step, trace, varName);

  DSATopology topo = DSATopology::GENERIC_SCALAR;
  if (prof.call_stack_recursion_depth >= 1 && (varName == "call_stack" || targetVarName.empty())) {
    topo = DSATopology::RECURSION_TREE;
  } else if (prof.collection_dimension == 2 || prof.access_pattern == MutationAccessPattern::STRIDED_2D) {
    topo = DSATopology::GRID_2D;
  } else if (prof.pointer_graph.max_out_degree == 2 || prof.self_referential_field_count == 2) {
    topo = DSATopology::BINARY_TREE;
  } else if (prof.pointer_graph.max_out_degree == 1 || prof.self_referential_field_count == 1) {
    topo = DSATopology::LINKED_LIST;
  } else if (prof.pointer_graph.max_out_degree > 2) {
    topo = DSATopology::GENERAL_TREE;
  } else if (prof.access_pattern == MutationAccessPattern::LIFO) {
    topo = DSATopology::STACK;
  } else if (prof.access_pattern == MutationAccessPattern::FIFO) {
    topo = DSATopology::QUEUE;
  } else if (prof.collection_dimension == 1) {
    topo = DSATopology::SEQUENCE_1D;
  }

  return buildGraph(step, trace, varName, topo);
}
