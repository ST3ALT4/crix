#include "topology_detector.h"
#include "runtime/behavior_analyzer.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

static void extract_binary_tree_recursive(
    const std::string &node_id,
    const std::string &node_type,
    const std::vector<std::pair<std::string, RuntimeValue>> &fields,
    TopologyGraph &g,
    std::unordered_set<std::string> &visited,
    const std::string &var_alias = "",
    int depth = 0) {
  if (depth > 20 || visited.count(node_id)) return;
  visited.insert(node_id);

  // Extract primitive payload value (zero-name invariant)
  std::string node_val = "";
  for (const auto &f : fields) {
    if (f.second.kind == ValueKind::PRIMITIVE && !f.second.to_string().empty() &&
        f.second.to_string().find("error:") == std::string::npos) {
      node_val = f.second.to_string();
      break;
    }
  }

  TopologyNode tnode;
  tnode.id = node_id;
  tnode.type = node_type;
  tnode.label = node_val.empty() ? node_id : node_val;
  if (!var_alias.empty()) {
    tnode.pointer_labels.push_back(var_alias);
  }
  g.nodes.push_back(tnode);

  // Discover child pointer fields (self-referential or pointer type)
  int branch_idx = 0;
  for (const auto &f : fields) {
    std::string addr = BehaviorAnalyzer::extract_address(f.second.raw_value);
    if (!addr.empty() && !BehaviorAnalyzer::is_null_address(addr)) {
      std::string side = (branch_idx == 0) ? "left" : "right";
      branch_idx++;

      TopologyEdge edge;
      edge.from_id = node_id;
      edge.to_id = addr;
      edge.label = side;
      g.edges.push_back(edge);

      // Recurse dynamically on child's fields
      extract_binary_tree_recursive(addr, f.second.type_name, f.second.fields, g, visited, "", depth + 1);

      if (branch_idx >= 2) break;
    }
  }
}

TopologyGraph TopologyDetector::buildGraph(const StepRecord &step,
                                           const ExecutionTrace &trace,
                                           const std::string &targetVarName,
                                           DSATopology topology) {
  (void)trace;
  TopologyGraph g;
  g.topology = topology;

  if (step.variables.empty() && topology != DSATopology::RECURSION_TREE) {
    return g;
  }

  // ── 1. Recursion Tree Layout ──────────────────────────────────────────────
  if (topology == DSATopology::RECURSION_TREE) {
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
          summary += frame.variables[vi].first + "=" +
                     frame.variables[vi].second.to_string();
        }
        summary += "]";
      }
      node.label      = summary;
      node.is_mutated = (i == 0);
      g.nodes.push_back(node);
      if (i + 1 < step.call_stack.size()) {
        TopologyEdge edge;
        edge.from_id = std::to_string(i + 1);
        edge.to_id   = std::to_string(i);
        edge.label   = "calls";
        g.edges.push_back(edge);
      }
    }
    return g;
  }

  // ── 2. Select Target Variable ─────────────────────────────────────────────
  const std::pair<std::string, RuntimeValue> *chosen = nullptr;
  if (!targetVarName.empty()) {
    for (const auto &v : step.variables) {
      if (v.first == targetVarName) { chosen = &v; break; }
    }
  }
  if (!chosen) {
    for (const auto &v : step.variables) {
      if (v.second.kind == ValueKind::ARRAY && !v.second.elements.empty()) {
        chosen = &v; break;
      }
    }
  }
  if (!chosen) {
    for (const auto &v : step.variables) {
      if (v.second.kind == ValueKind::POINTER || v.second.kind == ValueKind::STRUCT) {
        chosen = &v; break;
      }
    }
  }
  if (!chosen && !step.variables.empty()) chosen = &step.variables[0];
  if (!chosen) return g;

  const std::string   &varName = chosen->first;
  const RuntimeValue  &val     = chosen->second;

  const std::vector<std::pair<std::string, RuntimeValue>> *fields = nullptr;
  if (val.kind == ValueKind::STRUCT) fields = &val.fields;
  else if (val.kind == ValueKind::POINTER && !val.fields.empty()) fields = &val.fields;

  // ── 3. 2D Grid / Matrix Layout ───────────────────────────────────────────
  if (topology == DSATopology::GRID_2D && val.kind == ValueKind::ARRAY && !val.elements.empty()) {
    g.grid_rows = static_cast<int>(val.elements.size());
    g.grid_cols = val.elements[0].kind == ValueKind::ARRAY ? static_cast<int>(val.elements[0].elements.size()) : 1;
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
        g.nodes.push_back(node);
      }
    }
    return g;
  }

  // ── 4. Binary Tree Layout (Pure Pointer Address Topology) ─────────────────
  if (topology == DSATopology::BINARY_TREE) {
    g.description = "Binary Tree / BST (" + varName + ")";
    std::unordered_set<std::string> visited;
    const auto *cur_fields = fields ? fields : &val.fields;
    extract_binary_tree_recursive(varName, val.type_name, *cur_fields, g, visited, varName, 0);
    return g;
  }

  // ── 5. Linked List Layout (Pure Pointer Address Topology) ─────────────────
  if (topology == DSATopology::LINKED_LIST) {
    g.description = "Linked List (" + varName + ")";
    TopologyNode node;
    node.id   = varName;
    node.type = val.type_name;
    node.label = varName;
    if (fields) {
      for (const auto &f : *fields) {
        if (f.second.kind == ValueKind::PRIMITIVE) {
          node.label = f.second.to_string();
          break;
        }
      }
    }
    node.pointer_labels.push_back(varName);

    // Collect all pointer variables in this step pointing to this address
    std::string root_addr = BehaviorAnalyzer::extract_address(val.raw_value);
    for (const auto &v : step.variables) {
      if (v.first != varName && v.second.kind == ValueKind::POINTER) {
        std::string v_addr = BehaviorAnalyzer::extract_address(v.second.raw_value);
        if (!root_addr.empty() && v_addr == root_addr) {
          node.pointer_labels.push_back(v.first);
        }
      }
    }
    g.nodes.push_back(node);

    // Follow the outgoing heap pointer address
    if (fields) {
      for (const auto &f : *fields) {
        std::string next_addr = BehaviorAnalyzer::extract_address(f.second.raw_value);
        if (!next_addr.empty() && !BehaviorAnalyzer::is_null_address(next_addr)) {
          TopologyNode nextNode;
          nextNode.id   = next_addr;
          nextNode.type = f.second.type_name;
          std::string addrShort = next_addr.size() > 6 ? next_addr.substr(0, 6) : next_addr;
          nextNode.label = "node (" + addrShort + ")";

          for (const auto &v : step.variables) {
            if (v.second.kind == ValueKind::POINTER) {
              std::string v_addr = BehaviorAnalyzer::extract_address(v.second.raw_value);
              if (v_addr == next_addr) {
                nextNode.pointer_labels.push_back(v.first);
              }
            }
          }
          g.nodes.push_back(nextNode);

          TopologyEdge edge;
          edge.from_id = node.id;
          edge.to_id   = nextNode.id;
          edge.label   = "link";
          g.edges.push_back(edge);
          break;
        }
      }
    }
    return g;
  }

  // ── 6. Hash Map Layout ────────────────────────────────────────────────────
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
    g.nodes.push_back(node);
    return g;
  }

  // ── 7. 1D Sequence, Stack, Queue Layout ───────────────────────────────────
  if (topology == DSATopology::SEQUENCE_1D || topology == DSATopology::STACK || topology == DSATopology::QUEUE) {
    if (topology == DSATopology::STACK) {
      g.description = "Stack (" + varName + ")";
    } else if (topology == DSATopology::QUEUE) {
      g.description = "Queue (" + varName + ")";
    } else {
      g.description = "Sequence (" + std::to_string(val.elements.size()) + " elements)";
    }

    const size_t count = val.elements.size();
    std::unordered_set<size_t> mutatedIdx;
    for (const auto &mut : step.delta.array_mutations) {
      if (mut.variable_name == varName) mutatedIdx.insert(mut.index);
    }

    for (size_t idx = 0; idx < count; ++idx) {
      TopologyNode node;
      node.id         = std::to_string(idx);
      node.label      = val.elements[idx].to_string();
      node.type       = "[" + std::to_string(idx) + "]";
      node.is_mutated = (mutatedIdx.count(idx) > 0);

      // Attach integer index cursors from variables
      for (const auto &v : step.variables) {
        if (v.second.kind == ValueKind::PRIMITIVE) {
          try {
            int64_t val_num = std::stoll(v.second.raw_value);
            if (val_num == static_cast<int64_t>(idx)) {
              node.pointer_labels.push_back(v.first);
            }
          } catch (...) {}
        }
      }
      g.nodes.push_back(node);
    }
    return g;
  }

  // ── 8. Fallback: Generic Scalar ───────────────────────────────────────────
  g.description = "Scalar (" + varName + ")";
  TopologyNode node;
  node.id   = varName;
  node.label = val.to_string();
  node.type = val.type_name;
  node.is_mutated =
      std::find(step.delta.modified_vars.begin(), step.delta.modified_vars.end(),
                varName) != step.delta.modified_vars.end();
  g.nodes.push_back(node);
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

  std::string varName = targetVarName;
  if (varName.empty() && !step.variables.empty()) {
    varName = step.variables[0].first;
  }

  // Analyze behavioral dynamics and pointer memory graph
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
