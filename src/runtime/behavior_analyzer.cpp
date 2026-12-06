#include "runtime/behavior_analyzer.h"
#include "common/value_utils.h"
#include <algorithm>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

std::string BehaviorAnalyzer::extract_address(const std::string &raw) {
  return crix::extract_hex_address(raw);
}

bool BehaviorAnalyzer::is_null_address(const std::string &addr) {
  return crix::is_null_address(addr);
}

namespace {

int compute_recursion_depth(const StepRecord &step) {
  int depth = 0;
  for (size_t i = 0; i < step.call_stack.size(); ++i) {
    for (size_t j = i + 1; j < step.call_stack.size(); ++j) {
      if (!step.call_stack[i].name.empty() &&
          step.call_stack[i].name == step.call_stack[j].name) {
        depth++;
      }
    }
  }
  return depth;
}

int count_self_ref_in_fields(const std::string &parent_bare,
                             const std::vector<std::pair<std::string, RuntimeValue>> &fields) {
  int count = 0;
  for (const auto &f : fields) {
    std::string f_bare = crix::bare_type_name(f.second.type_name);
    if (!parent_bare.empty() && !f_bare.empty() && f_bare == parent_bare &&
        (f.second.kind == ValueKind::POINTER || f.second.type_name.find('*') != std::string::npos ||
         f.second.raw_value.find("0x") != std::string::npos)) {
      count++;
    }
  }
  return count;
}

int resolve_self_ref_fields(const StepRecord &step,
                            const RuntimeValue *val,
                            const std::vector<std::pair<std::string, RuntimeValue>> *fields) {
  std::string parent_bare = crix::bare_type_name(val->type_name);
  if (fields) {
    return count_self_ref_in_fields(parent_bare, *fields);
  }
  if (!parent_bare.empty() &&
      (val->kind == ValueKind::POINTER || val->type_name.find('*') != std::string::npos)) {
    for (const auto &v : step.variables) {
      if (crix::bare_type_name(v.second.type_name) == parent_bare && !v.second.fields.empty()) {
        int srf = count_self_ref_in_fields(parent_bare, v.second.fields);
        if (srf > 0) return srf;
      }
    }
  }
  return 0;
}

PointerGraphMetrics build_pointer_graph_metrics(
    const StepRecord &step,
    const RuntimeValue *val,
    const std::vector<std::pair<std::string, RuntimeValue>> *fields,
    int self_ref_fields) {
  PointerGraphMetrics metrics;
  std::string parent_bare = crix::bare_type_name(val->type_name);
  std::unordered_map<std::string, std::vector<std::string>> adj;
  std::unordered_map<std::string, int> in_degree;
  std::unordered_set<std::string> all_nodes;

  std::string root_addr = crix::extract_hex_address(val->raw_value);
  if (!root_addr.empty() && !crix::is_null_address(root_addr)) {
    all_nodes.insert(root_addr);
    if (fields) {
      for (const auto &f : *fields) {
        std::string target_addr = crix::extract_hex_address(f.second.raw_value);
        if (!target_addr.empty() && !crix::is_null_address(target_addr)) {
          adj[root_addr].push_back(target_addr);
          in_degree[target_addr]++;
          all_nodes.insert(target_addr);
        }
      }
    }
  }

  for (const auto &v : step.variables) {
    if (crix::bare_type_name(v.second.type_name) != parent_bare || v.second.fields.empty()) continue;
    if (v.second.kind != ValueKind::POINTER && v.second.type_name.find('*') == std::string::npos) continue;

    std::string src_addr = crix::extract_hex_address(v.second.raw_value);
    if (src_addr.empty() || crix::is_null_address(src_addr)) continue;
    all_nodes.insert(src_addr);

    for (const auto &f : v.second.fields) {
      if (crix::bare_type_name(f.second.type_name) != parent_bare) continue;
      std::string dst_addr = crix::extract_hex_address(f.second.raw_value);
      if (dst_addr.empty() || crix::is_null_address(dst_addr)) continue;

      all_nodes.insert(dst_addr);
      auto &neighbors = adj[src_addr];
      if (std::find(neighbors.begin(), neighbors.end(), dst_addr) == neighbors.end()) {
        neighbors.push_back(dst_addr);
        in_degree[dst_addr]++;
      }
    }
  }

  metrics.node_count = all_nodes.size();
  int max_out = 0;
  for (const auto &pair : adj) {
    max_out = std::max(max_out, static_cast<int>(pair.second.size()));
    metrics.edge_count += pair.second.size();
  }
  metrics.max_out_degree = (max_out == 0 && self_ref_fields > 0) ? self_ref_fields : max_out;

  for (const auto &pair : in_degree) {
    metrics.max_in_degree = std::max(metrics.max_in_degree, pair.second);
  }

  std::unordered_set<std::string> visited;
  std::unordered_set<std::string> rec_stack;
  auto dfs_cycle = [&](auto &self, const std::string &u) -> bool {
    visited.insert(u);
    rec_stack.insert(u);
    auto it = adj.find(u);
    if (it != adj.end()) {
      for (const auto &next : it->second) {
        if (rec_stack.count(next)) return true;
        if (!visited.count(next) && self(self, next)) return true;
      }
    }
    rec_stack.erase(u);
    return false;
  };

  for (const auto &node : all_nodes) {
    if (!visited.count(node) && dfs_cycle(dfs_cycle, node)) {
      metrics.has_cycle = true;
      break;
    }
  }
  return metrics;
}

bool has_converging_window_pattern(const ExecutionTrace &trace,
                                   const std::string &varName,
                                   const RuntimeValue *val) {
  if (val->kind != ValueKind::ARRAY || val->elements.size() < 2) return false;
  const int64_t arr_len = static_cast<int64_t>(val->elements.size());
  std::unordered_map<std::string, std::vector<std::pair<size_t, int64_t>>> int_history;

  for (size_t si = 0; si < trace.steps.size(); ++si) {
    const auto &s = trace.steps[si];
    bool has_target = false;
    for (const auto &v : s.variables) {
      if (v.first == varName && v.second.kind == ValueKind::ARRAY) {
        has_target = true;
        break;
      }
    }
    if (!has_target) continue;

    for (const auto &v : s.variables) {
      if (v.first == varName || v.second.kind != ValueKind::PRIMITIVE ||
          v.second.type_name.find('*') != std::string::npos) {
        continue;
      }
      int64_t num = 0;
      if (crix::parse_strict_int64(v.second.raw_value, num) && num >= 0 && num < arr_len) {
        int_history[v.first].push_back({si, num});
      }
    }
  }

  for (auto itA = int_history.begin(); itA != int_history.end(); ++itA) {
    if (itA->second.size() < 2) continue;
    for (auto itB = std::next(itA); itB != int_history.end(); ++itB) {
      if (itB->second.size() < 2) continue;
      std::vector<std::pair<int64_t, int64_t>> pairs;
      size_t ia = 0, ib = 0;
      while (ia < itA->second.size() && ib < itB->second.size()) {
        if (itA->second[ia].first == itB->second[ib].first) {
          pairs.push_back({itA->second[ia].second, itB->second[ib].second});
          ia++; ib++;
        } else if (itA->second[ia].first < itB->second[ib].first) {
          ia++;
        } else {
          ib++;
        }
      }
      if (pairs.size() >= 2) {
        auto [a0, b0] = pairs.front();
        auto [a1, b1] = pairs.back();
        if (a0 > b0) { std::swap(a0, b0); std::swap(a1, b1); }
        if (a0 >= 0 && b0 > a0 && b0 < arr_len &&
            a1 >= a0 && b1 <= b0 && (b1 - a1) < (b0 - a0)) {
          return true;
        }
      }
    }
  }
  return false;
}

void analyze_mutation_history(const ExecutionTrace &trace,
                              const std::string &varName,
                              const RuntimeValue *val,
                              BehavioralProfile &prof) {
  std::vector<size_t> single_write_indices;
  std::vector<std::string> prev_elements;
  bool has_prev_elements = false;
  int size_grows = 0, size_shrinks = 0, front_shifts = 0;
  bool has_scattered_writes = false;

  for (const auto &s : trace.steps) {
    std::vector<size_t> step_write_indices;
    for (const auto &am : s.delta.array_mutations) {
      if (am.variable_name == varName) {
        prof.total_mutations++;
        step_write_indices.push_back(am.index);
      }
    }
    for (const auto &mv : s.delta.modified_vars) {
      if (mv == varName) prof.total_mutations++;
    }

    if (step_write_indices.size() == 1) {
      single_write_indices.push_back(step_write_indices[0]);
    } else if (step_write_indices.size() == 2) {
      has_scattered_writes = true;
    }

    for (const auto &v : s.variables) {
      if (v.first == varName && v.second.kind == ValueKind::ARRAY) {
        std::vector<std::string> curr_elements;
        curr_elements.reserve(v.second.elements.size());
        for (const auto &el : v.second.elements) curr_elements.push_back(el.to_string());
        if (has_prev_elements) {
          if (curr_elements.size() > prev_elements.size()) {
            size_grows++;
          } else if (curr_elements.size() < prev_elements.size()) {
            size_shrinks++;
            if (prev_elements.size() >= 2 && !curr_elements.empty() && curr_elements[0] == prev_elements[1]) {
              front_shifts++;
            }
          }
        }
        prev_elements = std::move(curr_elements);
        has_prev_elements = true;
        break;
      }
    }
  }

  if (prof.access_pattern == MutationAccessPattern::NONE) {
    if (front_shifts > 0 && size_grows > 0) {
      prof.access_pattern = MutationAccessPattern::FIFO;
    } else if (size_grows > 0 && size_shrinks > 0) {
      prof.access_pattern = MutationAccessPattern::LIFO;
    } else if (single_write_indices.size() >= 3) {
      bool bounded = true, has_fwd = false, has_bwd = false;
      for (size_t k = 1; k < single_write_indices.size(); ++k) {
        int64_t diff = static_cast<int64_t>(single_write_indices[k]) -
                       static_cast<int64_t>(single_write_indices[k - 1]);
        if (std::abs(diff) > 1) { bounded = false; break; }
        if (diff > 0) has_fwd = true;
        if (diff < 0) has_bwd = true;
      }
      if (bounded && has_fwd && has_bwd) {
        prof.access_pattern = MutationAccessPattern::LIFO;
      } else if (!bounded) {
        has_scattered_writes = true;
      }
    }
  }

  if (prof.access_pattern == MutationAccessPattern::NONE && has_converging_window_pattern(trace, varName, val)) {
    prof.access_pattern = MutationAccessPattern::CONVERGING;
  }
  if (prof.access_pattern == MutationAccessPattern::NONE && has_scattered_writes) {
    prof.access_pattern = MutationAccessPattern::RANDOM;
  }
}

void collect_reachable_addrs(const RuntimeValue &val,
                             std::unordered_set<std::string> &visited,
                             int depth = 0) {
  if (depth > 64) return;
  std::string addr = crix::extract_hex_address(val.raw_value);
  if (!addr.empty() && !crix::is_null_address(addr) && !visited.insert(addr).second) {
    return;
  }
  for (const auto &f : val.fields) {
    if (f.second.kind == ValueKind::POINTER || f.second.kind == ValueKind::STRUCT ||
        f.second.type_name.find('*') != std::string::npos) {
      collect_reachable_addrs(f.second, visited, depth + 1);
    } else if (f.second.kind == ValueKind::ARRAY) {
      for (const auto &el : f.second.elements) {
        if (el.kind == ValueKind::POINTER || el.kind == ValueKind::STRUCT) {
          collect_reachable_addrs(el, visited, depth + 1);
        }
      }
    }
  }
}

struct IntSample {
  size_t step_idx;
  int epoch;
  int64_t val;
  size_t arr_len;
};

struct TraceRoleStats {
  std::unordered_map<std::string, int> steps_present;
  std::unordered_map<std::string, int> steps_mutated;
  std::unordered_map<std::string, int> ptr_reassigned;
  std::unordered_map<std::string, int> int_changes;
  std::unordered_map<std::string, std::vector<IntSample>> int_history;
};

TraceRoleStats collect_trace_role_stats(const ExecutionTrace &trace) {
  TraceRoleStats stats;
  std::unordered_map<std::string, std::string> last_ptr_addr;
  std::unordered_map<std::string, int64_t> last_int_val;
  std::unordered_map<std::string, int> var_epoch;
  std::unordered_set<std::string> prev_step_vars;

  for (size_t si = 0; si < trace.steps.size(); ++si) {
    const auto &s = trace.steps[si];
    std::unordered_set<std::string> step_mut_set(s.delta.modified_vars.begin(), s.delta.modified_vars.end());
    for (const auto &am : s.delta.array_mutations) step_mut_set.insert(am.variable_name);

    size_t step_max_arr = 0;
    std::unordered_set<std::string> curr_step_vars;
    for (const auto &v : s.variables) {
      curr_step_vars.insert(v.first);
      if (v.second.kind == ValueKind::ARRAY && v.second.elements.size() > step_max_arr) {
        step_max_arr = v.second.elements.size();
      }
    }

    for (const auto &pv : prev_step_vars) {
      if (!curr_step_vars.count(pv)) {
        last_int_val.erase(pv);
        last_ptr_addr.erase(pv);
        var_epoch[pv]++;
      }
    }

    for (const auto &v : s.variables) {
      const std::string &name = v.first;
      const RuntimeValue &rv = v.second;
      stats.steps_present[name]++;
      if (step_mut_set.count(name)) stats.steps_mutated[name]++;

      if (rv.kind == ValueKind::POINTER || rv.type_name.find('*') != std::string::npos) {
        std::string addr = crix::extract_hex_address(rv.raw_value);
        if (!addr.empty() && !crix::is_null_address(addr)) {
          auto it = last_ptr_addr.find(name);
          if (it != last_ptr_addr.end() && it->second != addr) stats.ptr_reassigned[name]++;
          last_ptr_addr[name] = addr;
        }
      } else if (rv.kind == ValueKind::PRIMITIVE) {
        int64_t num = 0;
        if (crix::parse_strict_int64(rv.raw_value, num)) {
          auto it = last_int_val.find(name);
          if (it != last_int_val.end() && it->second != num) stats.int_changes[name]++;
          last_int_val[name] = num;
          if (step_max_arr >= 2 && num >= 0 && num <= static_cast<int64_t>(step_max_arr)) {
            stats.int_history[name].push_back({si, var_epoch[name], num, step_max_arr});
          }
        }
      }
    }
    prev_step_vars = std::move(curr_step_vars);
  }
  return stats;
}

std::unordered_set<std::string> detect_monotonic_partner_vars(const TraceRoleStats &stats,
                                                              size_t max_array_len) {
  std::unordered_set<std::string> partners;
  if (max_array_len < 2) return partners;

  for (auto itA = stats.int_history.begin(); itA != stats.int_history.end(); ++itA) {
    if (itA->second.size() < 2) continue;
    for (auto itB = std::next(itA); itB != stats.int_history.end(); ++itB) {
      if (itB->second.size() < 2) continue;
      std::vector<std::tuple<int64_t, int64_t, size_t>> pairs;
      size_t ia = 0, ib = 0;
      int epochA = itA->second.back().epoch;
      int epochB = itB->second.back().epoch;
      while (ia < itA->second.size() && ib < itB->second.size()) {
        if (itA->second[ia].epoch != epochA) { ia++; continue; }
        if (itB->second[ib].epoch != epochB) { ib++; continue; }
        if (itA->second[ia].step_idx == itB->second[ib].step_idx) {
          pairs.push_back({itA->second[ia].val, itB->second[ib].val, itA->second[ia].arr_len});
          ia++; ib++;
        } else if (itA->second[ia].step_idx < itB->second[ib].step_idx) {
          ia++;
        } else {
          ib++;
        }
      }
      if (pairs.size() < 3) continue;

      bool a_nondec = true, b_noninc = true, a_noninc = true, b_nondec = true;
      int a_changed = 0, b_changed = 0;
      for (size_t k = 1; k < pairs.size(); ++k) {
        auto [pa, pb, _0] = pairs[k - 1];
        auto [ca, cb, _1] = pairs[k];
        (void)_0; (void)_1;
        if (ca < pa) a_nondec = false;
        if (cb > pb) b_noninc = false;
        if (ca > pa) a_noninc = false;
        if (cb < pb) b_nondec = false;
        if (ca != pa) a_changed++;
        if (cb != pb) b_changed++;
      }
      auto [a0, b0, arr0] = pairs.front();
      auto [a1, b1, _2] = pairs.back();
      (void)_2;
      int64_t arr_len = static_cast<int64_t>(arr0);
      bool both_active = (a_changed + b_changed >= 2);
      bool conv_ab = (a0 >= 0 && b0 > a0 && b0 < arr_len && a_nondec && b_noninc && (b1 - a1) < (b0 - a0));
      bool conv_ba = (b0 >= 0 && a0 > b0 && a0 < arr_len && b_nondec && a_noninc && (a1 - b1) < (a0 - b0));
      if (both_active && (conv_ab || conv_ba)) {
        partners.insert(itA->first);
        partners.insert(itB->first);
      }
    }
  }
  return partners;
}

} // namespace

BehavioralProfile BehaviorAnalyzer::analyze(const StepRecord &step,
                                           const ExecutionTrace &trace,
                                           const std::string &varName) {
  BehavioralProfile prof;
  prof.call_stack_recursion_depth = compute_recursion_depth(step);

  const RuntimeValue *val = nullptr;
  for (const auto &v : step.variables) {
    if (v.first == varName) { val = &v.second; break; }
  }
  if (!val) return prof;

  if (val->kind == ValueKind::ARRAY) {
    prof.collection_dimension = 1;
    prof.total_elements = val->elements.size();
    if (!val->elements.empty() && val->elements[0].kind == ValueKind::ARRAY) {
      prof.collection_dimension = 2;
      prof.access_pattern = MutationAccessPattern::STRIDED_2D;
    }
  }

  const std::vector<std::pair<std::string, RuntimeValue>> *fields = nullptr;
  if (val->kind == ValueKind::STRUCT) fields = &val->fields;
  else if (val->kind == ValueKind::POINTER && !val->fields.empty()) fields = &val->fields;

  prof.self_referential_field_count = resolve_self_ref_fields(step, val, fields);
  prof.pointer_graph = build_pointer_graph_metrics(step, val, fields, prof.self_referential_field_count);

  if (prof.total_elements == 0) {
    if (prof.pointer_graph.node_count > 0) prof.total_elements = prof.pointer_graph.node_count;
    else if (fields && !fields->empty())   prof.total_elements = 1;
  }

  analyze_mutation_history(trace, varName, val, prof);
  return prof;
}

std::vector<VariableRoleProfile> BehaviorAnalyzer::analyze_roles(const StepRecord &step,
                                                                 const ExecutionTrace &trace) {
  std::vector<VariableRoleProfile> profiles;
  profiles.reserve(step.variables.size());
  if (step.variables.empty()) return profiles;

  const size_t n_steps = std::max<size_t>(1, trace.steps.size());
  size_t max_array_len = 0;
  for (const auto &v : step.variables) {
    if (v.second.kind == ValueKind::ARRAY && v.second.elements.size() > max_array_len) {
      max_array_len = v.second.elements.size();
    }
  }

  TraceRoleStats stats = collect_trace_role_stats(trace);
  std::unordered_set<std::string> monotonic_partners = detect_monotonic_partner_vars(stats, max_array_len);

  struct PtrInfo {
    std::string bare;
    std::string root_addr;
    std::unordered_set<std::string> reachable;
    int reassignments = 0;
  };
  std::vector<PtrInfo> ptr_infos(step.variables.size());
  std::unordered_map<std::string, size_t> primary_idx_by_type;

  for (size_t i = 0; i < step.variables.size(); ++i) {
    const auto &v = step.variables[i];
    PtrInfo &pi = ptr_infos[i];
    pi.bare = crix::bare_type_name(v.second.type_name);
    pi.root_addr = crix::extract_hex_address(v.second.raw_value);
    auto r_it = stats.ptr_reassigned.find(v.first);
    pi.reassignments = (r_it != stats.ptr_reassigned.end()) ? r_it->second : 0;

    if (v.second.kind == ValueKind::POINTER || v.second.kind == ValueKind::STRUCT ||
        v.second.type_name.find('*') != std::string::npos) {
      collect_reachable_addrs(v.second, pi.reachable);
    }
    if (!pi.bare.empty() && !pi.reachable.empty()) {
      auto best_it = primary_idx_by_type.find(pi.bare);
      if (best_it == primary_idx_by_type.end() ||
          pi.reachable.size() > ptr_infos[best_it->second].reachable.size() ||
          (pi.reachable.size() == ptr_infos[best_it->second].reachable.size() &&
           pi.reassignments < ptr_infos[best_it->second].reassignments)) {
        primary_idx_by_type[pi.bare] = i;
      }
    }
  }

  std::string dominant_bare;
  size_t dominant_reach = 0;
  for (const auto &kv : primary_idx_by_type) {
    if (ptr_infos[kv.second].reachable.size() > dominant_reach) {
      dominant_reach = ptr_infos[kv.second].reachable.size();
      dominant_bare = kv.first;
    }
  }

  for (size_t i = 0; i < step.variables.size(); ++i) {
    const auto &v = step.variables[i];
    const PtrInfo &pi = ptr_infos[i];
    VariableRoleProfile rp;
    rp.var_name = v.first;

    if (v.second.kind == ValueKind::ARRAY) {
      rp.is_composite = 1;
      rp.reachable_nodes = static_cast<int>(v.second.elements.size());
    } else if (v.second.kind == ValueKind::STRUCT ||
               (v.second.kind == ValueKind::POINTER && (!v.second.fields.empty() || !pi.reachable.empty()))) {
      rp.is_composite = 1;
      rp.reachable_nodes = static_cast<int>(pi.reachable.empty() ? 1 : pi.reachable.size());
    }

    if (!dominant_bare.empty() && pi.bare == dominant_bare) {
      rp.same_type_as_primary = 1;
    }
    if (!pi.bare.empty() && primary_idx_by_type.count(pi.bare)) {
      size_t root_i = primary_idx_by_type[pi.bare];
      if (root_i != i) {
        const PtrInfo &root_pi = ptr_infos[root_i];
        bool in_sub = !pi.root_addr.empty() && root_pi.reachable.count(pi.root_addr) > 0;
        if (in_sub && (pi.reachable.size() < root_pi.reachable.size() || pi.reassignments > root_pi.reassignments)) {
          rp.addr_in_primary_subgraph = 1;
        }
      }
    }
    rp.ptr_reassigned_steps = pi.reassignments;

    if (v.second.kind == ValueKind::PRIMITIVE && v.second.type_name.find('*') == std::string::npos) {
      int64_t num = 0;
      if (max_array_len > 0 && crix::parse_strict_int64(v.second.raw_value, num) &&
          num >= 0 && num < static_cast<int64_t>(max_array_len)) {
        rp.in_array_bounds = 1;
      }
      auto ic_it = stats.int_changes.find(v.first);
      rp.int_value_changes = (ic_it != stats.int_changes.end()) ? ic_it->second : 0;
      if (monotonic_partners.count(v.first)) rp.monotonic_with_partner = 1;
    }

    int pres = stats.steps_present.count(v.first) ? stats.steps_present[v.first] : 1;
    int muts = stats.steps_mutated.count(v.first) ? stats.steps_mutated[v.first] : 0;
    rp.step_persistence = static_cast<int>((pres * 100) / n_steps);
    rp.mutation_ratio = static_cast<int>((muts * 100) / std::max(1, pres));

    profiles.push_back(std::move(rp));
  }
  return profiles;
}
