#include "runtime/graph_snapshotter.h"
#include <dap/protocol.h>
#include <algorithm>
#include <iostream>
#include <regex>
#include <unordered_map>
#include <unordered_set>

namespace {

static std::string extract_address(const std::string &raw) {
  // Looks for 0x[0-9a-fA-F]+ in strings like "0x555555559030" or "{0x555555559030}"
  std::smatch match;
  std::regex addr_regex("0x[0-9a-fA-F]+");
  if (std::regex_search(raw, match, addr_regex)) {
    return match.str();
  }
  return "";
}

static bool is_null_address(const std::string &addr) {
  if (addr.empty()) return true;
  for (size_t i = 2; i < addr.size(); ++i) {
    if (addr[i] != '0') return false;
  }
  return addr.rfind("0x", 0) == 0;
}

} // namespace

std::vector<GraphSnapshot> GraphSnapshotter::capture(
    dap::Session *session,
    int64_t frame_id,
    const TrackSpec &spec,
    const std::vector<GraphSnapshot> &prev_snaps) {
  std::vector<GraphSnapshot> snapshots;

  // 1. Evaluate all tracked variables first
  std::vector<TrackedVariableValue> evaluated_vars;
  std::unordered_map<std::string, std::string> var_addrs; // var_name -> hex addr (if pointer)

  for (const auto &v : spec.variables) {
    dap::EvaluateRequest ev;
    ev.expression = v.name;
    ev.frameId = frame_id;
    ev.context = "variables";

    auto fut = session->send(ev);
    auto res = fut.get();
    if (!res.error && !res.response.result.empty()) {
      std::string val_str = res.response.result;
      evaluated_vars.push_back({v.name, val_str, v.role});

      std::string addr = extract_address(val_str);
      if (!addr.empty() && !is_null_address(addr)) {
        var_addrs[v.name] = addr;
      }
    }
  }

  // 2. Capture each configured structure
  for (const auto &st : spec.structures) {
    GraphSnapshot snap;
    snap.structure_name = st.name;
    snap.topology = st.type;
    snap.variables = evaluated_vars;

    dap::EvaluateRequest ev;
    ev.expression = st.root;
    ev.frameId = frame_id;
    ev.context = "watch";

    auto fut = session->send(ev);
    auto res = fut.get();
    if (res.error || res.response.result.empty()) {
      snapshots.push_back(snap);
      continue;
    }

    std::string root_result = res.response.result;
    int64_t root_var_ref = res.response.variablesReference;

    // Detect if this is an array or pointer/struct
    bool is_array = (st.type == "array") ||
                    (res.response.type.has_value() && res.response.type.value().find('[') != std::string::npos);

    if (is_array) {
      snap.topology = "array";
      if (root_var_ref > 0) {
        dap::VariablesRequest vr;
        vr.variablesReference = root_var_ref;
        auto vfut = session->send(vr);
        auto vres = vfut.get();

        if (!vres.error) {
          for (size_t idx = 0; idx < vres.response.variables.size(); ++idx) {
            const auto &elem = vres.response.variables[idx];
            SnapshotNode node;
            node.id = "[" + std::to_string(idx) + "]";
            node.value = elem.value;
            node.type_name = elem.type.value("");

            // Check if any tracked variable corresponds to this index
            for (const auto &tv : evaluated_vars) {
              if (tv.value == std::to_string(idx)) {
                node.pointer_labels.push_back(tv.name);
              }
            }
            snap.nodes.push_back(node);
          }
        }
      }
      snapshots.push_back(snap);
      continue;
    }

    // Pointer-based structure (List, Tree, Graph)
    std::string root_addr = extract_address(root_result);
    if (root_addr.empty() || is_null_address(root_addr)) {
      snapshots.push_back(snap);
      continue;
    }

    if (snap.topology == "auto") {
      snap.topology = "list";
    }

    // Traversal queue: {address, variablesReference}
    struct WorkItem {
      std::string addr;
      int64_t var_ref;
    };

    std::vector<WorkItem> queue;
    std::unordered_set<std::string> visited;
    queue.push_back({root_addr, root_var_ref});

    const size_t max_nodes = 50;

    while (!queue.empty() && snap.nodes.size() < max_nodes) {
      WorkItem item = queue.back();
      queue.pop_back();

      if (visited.count(item.addr)) continue;
      visited.insert(item.addr);

      SnapshotNode node;
      node.id = item.addr;
      node.type_name = st.name;

      // Bind pointers that reference this node
      if (item.addr == root_addr) {
        node.pointer_labels.push_back(st.root);
      }
      for (const auto &va : var_addrs) {
        if (va.second == item.addr) {
          if (std::find(node.pointer_labels.begin(), node.pointer_labels.end(), va.first) == node.pointer_labels.end()) {
            node.pointer_labels.push_back(va.first);
          }
        }
      }

      int64_t var_ref = item.var_ref;
      if (var_ref == 0) {
        // Fallback: evaluate expression directly
        dap::EvaluateRequest cast_ev;
        cast_ev.expression = "*(" + item.addr + ")";
        cast_ev.frameId = frame_id;
        auto cfut = session->send(cast_ev);
        auto cres = cfut.get();
        if (!cres.error) {
          var_ref = cres.response.variablesReference;
          node.value = cres.response.result;
        }
      }

      if (var_ref > 0) {
        dap::VariablesRequest vr;
        vr.variablesReference = var_ref;
        auto vfut = session->send(vr);
        auto vres = vfut.get();

        if (!vres.error) {
          std::string scalar_val;
          for (const auto &field : vres.response.variables) {
            std::string field_name = field.name;
            std::string field_val = field.value;
            std::string field_addr = extract_address(field_val);

            // Is this a pointer edge?
            bool is_edge = false;
            if (!st.edge_fields.empty()) {
              if (std::find(st.edge_fields.begin(), st.edge_fields.end(), field_name) != st.edge_fields.end()) {
                is_edge = true;
              }
            } else if (!field_addr.empty() && field.type.value("").find('*') != std::string::npos) {
              is_edge = true;
            }

            if (is_edge) {
              if (!field_addr.empty() && !is_null_address(field_addr)) {
                SnapshotEdge edge;
                edge.from_id = item.addr;
                edge.to_id = field_addr;
                edge.label = field_name;
                snap.edges.push_back(edge);

                if (!visited.count(field_addr)) {
                  queue.push_back({field_addr, field.variablesReference});
                }
              }
            } else {
              // Value / scalar field
              bool is_val = false;
              if (!st.value_fields.empty()) {
                if (std::find(st.value_fields.begin(), st.value_fields.end(), field_name) != st.value_fields.end()) {
                  is_val = true;
                }
              } else {
                is_val = true;
              }

              if (is_val) {
                if (!scalar_val.empty()) scalar_val += ", ";
                scalar_val += field_val;
              }
            }
          }

          if (!scalar_val.empty()) {
            node.value = scalar_val;
          } else if (node.value.empty()) {
            node.value = item.addr;
          }
        }
      }

      if (node.value.empty()) {
        node.value = item.addr;
      }

      snap.nodes.push_back(node);
    }

    snapshots.push_back(snap);
  }

  // 3. Diff against previous step
  diff_snapshots(prev_snaps, snapshots);

  return snapshots;
}
