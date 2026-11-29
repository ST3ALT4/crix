#include "common/graph_snapshot.h"
#include <sstream>
#include <unordered_map>
#include <unordered_set>

std::string GraphSnapshot::to_string() const {
  std::ostringstream ss;
  ss << "[" << topology << ": " << structure_name << "] ";

  if (topology == "list" || topology == "tree" || topology == "graph") {
    ss << "Nodes(" << nodes.size() << "): ";
    for (size_t i = 0; i < nodes.size(); ++i) {
      if (i > 0) ss << " -> ";
      const auto &n = nodes[i];
      if (n.is_new) ss << "+";
      ss << "[" << n.value;
      if (!n.pointer_labels.empty()) {
        ss << " (";
        for (size_t p = 0; p < n.pointer_labels.size(); ++p) {
          if (p > 0) ss << ", ";
          ss << n.pointer_labels[p];
        }
        ss << ")";
      }
      ss << "]";
    }
  } else if (topology == "array") {
    ss << "Elements: [";
    for (size_t i = 0; i < nodes.size(); ++i) {
      if (i > 0) ss << ", ";
      const auto &n = nodes[i];
      ss << n.value;
      if (!n.pointer_labels.empty()) {
        ss << " (";
        for (size_t p = 0; p < n.pointer_labels.size(); ++p) {
          if (p > 0) ss << ", ";
          ss << n.pointer_labels[p];
        }
        ss << ")";
      }
    }
    ss << "]";
  }

  if (!variables.empty()) {
    ss << " | Vars: ";
    for (size_t i = 0; i < variables.size(); ++i) {
      if (i > 0) ss << ", ";
      ss << variables[i].name << "=" << variables[i].value;
      if (!variables[i].role.empty()) ss << " (" << variables[i].role << ")";
    }
  }

  return ss.str();
}

void diff_snapshots(const std::vector<GraphSnapshot> &prev_snaps,
                    std::vector<GraphSnapshot> &curr_snaps) {
  std::unordered_map<std::string, const GraphSnapshot*> prev_map;
  for (const auto &ps : prev_snaps) {
    prev_map[ps.structure_name] = &ps;
  }

  for (auto &cs : curr_snaps) {
    auto it = prev_map.find(cs.structure_name);
    if (it == prev_map.end()) {
      for (auto &n : cs.nodes) n.is_new = true;
      for (auto &e : cs.edges) e.is_modified = true;
      continue;
    }

    const GraphSnapshot *prev = it->second;
    std::unordered_map<std::string, std::string> prev_node_vals;
    for (const auto &pn : prev->nodes) {
      prev_node_vals[pn.id] = pn.value;
    }

    for (auto &cn : cs.nodes) {
      auto nit = prev_node_vals.find(cn.id);
      if (nit == prev_node_vals.end()) {
        cn.is_new = true;
      } else if (nit->second != cn.value) {
        cn.is_modified = true;
      }
    }

    std::unordered_set<std::string> prev_edges;
    for (const auto &pe : prev->edges) {
      prev_edges.insert(pe.from_id + "->" + pe.to_id + ":" + pe.label);
    }

    for (auto &ce : cs.edges) {
      std::string edge_key = ce.from_id + "->" + ce.to_id + ":" + ce.label;
      if (prev_edges.find(edge_key) == prev_edges.end()) {
        ce.is_modified = true;
      }
    }
  }
}
