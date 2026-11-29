#include "runtime/behavior_analyzer.h"
#include <regex>
#include <algorithm>
#include <queue>
#include <cctype>

std::string BehaviorAnalyzer::extract_address(const std::string &raw) {
  std::smatch match;
  std::regex addr_regex("0x[0-9a-fA-F]+");
  if (std::regex_search(raw, match, addr_regex)) {
    return match.str();
  }
  return "";
}

bool BehaviorAnalyzer::is_null_address(const std::string &addr) {
  if (addr.empty() || addr == "0" || addr == "NULL" || addr == "nullptr") return true;
  if (addr.rfind("0x", 0) == 0) {
    for (size_t i = 2; i < addr.size(); ++i) {
      if (addr[i] != '0') return false;
    }
    return true;
  }
  return false;
}

static std::string bare_type(const std::string &t) {
  std::string r;
  r.reserve(t.size());
  for (char c : t) {
    if (c == '*' || c == '&' || c == ' ') continue;
    r += std::tolower(static_cast<unsigned char>(c));
  }
  if (r.size() > 5 && r.substr(0, 5) == "const") r = r.substr(5);
  auto pos = r.rfind(':');
  if (pos != std::string::npos) r = r.substr(pos + 1);
  return r;
}

BehavioralProfile BehaviorAnalyzer::analyze(const StepRecord &step,
                                           const ExecutionTrace &trace,
                                           const std::string &varName) {
  BehavioralProfile prof;

  // 1. Recursion depth from call stack
  for (size_t i = 0; i < step.call_stack.size(); ++i) {
    for (size_t j = i + 1; j < step.call_stack.size(); ++j) {
      if (!step.call_stack[i].name.empty() &&
          step.call_stack[i].name == step.call_stack[j].name) {
        prof.call_stack_recursion_depth++;
      }
    }
  }

  // Find target variable
  const RuntimeValue *val = nullptr;
  for (const auto &v : step.variables) {
    if (v.first == varName) {
      val = &v.second;
      break;
    }
  }

  if (!val) {
    return prof;
  }

  // 2. Collection dimension & element count
  if (val->kind == ValueKind::ARRAY) {
    prof.collection_dimension = 1;
    prof.total_elements = val->elements.size();
    if (!val->elements.empty() && val->elements[0].kind == ValueKind::ARRAY) {
      prof.collection_dimension = 2;
      prof.access_pattern = MutationAccessPattern::STRIDED_2D;
    }
  }

  // 3. Self-referential type count in struct / pointer fields
  std::string parent_bare = bare_type(val->type_name);
  const std::vector<std::pair<std::string, RuntimeValue>> *fields = nullptr;
  if (val->kind == ValueKind::STRUCT) fields = &val->fields;
  else if (val->kind == ValueKind::POINTER && !val->fields.empty()) fields = &val->fields;

  if (fields) {
    for (const auto &f : *fields) {
      std::string f_bare = bare_type(f.second.type_name);
      if (!parent_bare.empty() && !f_bare.empty() && f_bare == parent_bare &&
          (f.second.kind == ValueKind::POINTER || f.second.type_name.find('*') != std::string::npos ||
           f.second.raw_value.find("0x") != std::string::npos)) {
        prof.self_referential_field_count++;
      }
    }
  }

  // 4. Pointer graph construction from memory addresses
  std::unordered_map<std::string, std::vector<std::string>> adj;
  std::unordered_map<std::string, int> in_degree;
  std::unordered_set<std::string> all_nodes;

  // Check root address
  std::string root_addr = extract_address(val->raw_value);
  if (!root_addr.empty() && !is_null_address(root_addr)) {
    all_nodes.insert(root_addr);
  }

  // Add edges from fields
  if (fields && !root_addr.empty() && !is_null_address(root_addr)) {
    for (const auto &f : *fields) {
      std::string target_addr = extract_address(f.second.raw_value);
      if (!target_addr.empty() && !is_null_address(target_addr)) {
        adj[root_addr].push_back(target_addr);
        in_degree[target_addr]++;
        all_nodes.insert(target_addr);
      }
    }
  }

  // Also discover other node addresses and links from variables matching the same type
  for (const auto &v : step.variables) {
    if (bare_type(v.second.type_name) == parent_bare &&
        (v.second.kind == ValueKind::POINTER || v.second.type_name.find('*') != std::string::npos) &&
        !v.second.fields.empty()) {
      std::string src_addr = extract_address(v.second.raw_value);
      if (!src_addr.empty() && !is_null_address(src_addr)) {
        all_nodes.insert(src_addr);
        for (const auto &f : v.second.fields) {
          if (bare_type(f.second.type_name) == parent_bare) {
            std::string dst_addr = extract_address(f.second.raw_value);
            if (!dst_addr.empty() && !is_null_address(dst_addr)) {
              all_nodes.insert(dst_addr);
              auto &neighbors = adj[src_addr];
              if (std::find(neighbors.begin(), neighbors.end(), dst_addr) == neighbors.end()) {
                neighbors.push_back(dst_addr);
                in_degree[dst_addr]++;
              }
            }
          }
        }
      }
    }
  }

  prof.pointer_graph.node_count = all_nodes.size();
  size_t total_edges = 0;
  int max_out = 0;
  for (const auto &pair : adj) {
    int out_deg = static_cast<int>(pair.second.size());
    if (out_deg > max_out) max_out = out_deg;
    total_edges += pair.second.size();
  }
  if (max_out == 0 && prof.self_referential_field_count > 0) {
    max_out = prof.self_referential_field_count;
  }
  prof.pointer_graph.edge_count = total_edges;
  prof.pointer_graph.max_out_degree = max_out;

  int max_in = 0;
  for (const auto &pair : in_degree) {
    if (pair.second > max_in) max_in = pair.second;
  }
  prof.pointer_graph.max_in_degree = max_in;

  // Cycle detection in pointer graph (using DFS recursion stack)
  std::unordered_set<std::string> visited;
  std::unordered_set<std::string> rec_stack;
  bool cycle_found = false;

  auto dfs_cycle = [&](auto &self, const std::string &u) -> bool {
    visited.insert(u);
    rec_stack.insert(u);
    auto it = adj.find(u);
    if (it != adj.end()) {
      for (const auto &v : it->second) {
        if (rec_stack.count(v)) return true;
        if (!visited.count(v)) {
          if (self(self, v)) return true;
        }
      }
    }
    rec_stack.erase(u);
    return false;
  };

  for (const auto &node : all_nodes) {
    if (!visited.count(node)) {
      if (dfs_cycle(dfs_cycle, node)) {
        cycle_found = true;
        break;
      }
    }
  }
  prof.pointer_graph.has_cycle = cycle_found;

  // 5. Mutation analysis across trace
  std::vector<size_t> mutated_indices;
  for (const auto &s : trace.steps) {
    for (const auto &am : s.delta.array_mutations) {
      if (am.variable_name == varName) {
        prof.total_mutations++;
        mutated_indices.push_back(am.index);
      }
    }
    for (const auto &mv : s.delta.modified_vars) {
      if (mv == varName) {
        prof.total_mutations++;
      }
    }
  }

  // Check LIFO / FIFO access patterns on arrays
  if (prof.access_pattern == MutationAccessPattern::NONE && mutated_indices.size() >= 3) {
    bool is_lifo = true;
    for (size_t k = 1; k < mutated_indices.size(); ++k) {
      int64_t diff = static_cast<int64_t>(mutated_indices[k]) - static_cast<int64_t>(mutated_indices[k - 1]);
      if (std::abs(diff) > 1 && mutated_indices[k] != mutated_indices[k - 1]) {
        is_lifo = false;
        break;
      }
    }
    if (is_lifo) {
      prof.access_pattern = MutationAccessPattern::LIFO;
    }
  }

  // Check Converging Window pattern (e.g. binary search / two pointers)
  if (prof.access_pattern == MutationAccessPattern::NONE && val->kind == ValueKind::ARRAY) {
    // Look for two integer variables that move inward across steps
    for (size_t a = 0; a < step.variables.size(); ++a) {
      for (size_t b = a + 1; b < step.variables.size(); ++b) {
        if (step.variables[a].second.kind == ValueKind::PRIMITIVE &&
            step.variables[b].second.kind == ValueKind::PRIMITIVE) {
          try {
            int64_t va = std::stoll(step.variables[a].second.raw_value);
            int64_t vb = std::stoll(step.variables[b].second.raw_value);
            if (va >= 0 && vb >= va && vb < static_cast<int64_t>(val->elements.size())) {
              prof.access_pattern = MutationAccessPattern::CONVERGING;
              break;
            }
          } catch (...) {}
        }
      }
      if (prof.access_pattern == MutationAccessPattern::CONVERGING) break;
    }
  }

  return prof;
}
