#include "visualizer/structure_graph.h"

#include "common/value_utils.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace {

using Fields = std::vector<std::pair<std::string, RuntimeValue>>;

bool nullish(const RuntimeValue &v) {
  const std::string &r = v.raw_value;
  return r == "None" || r == "nil" || r == "<nil>" || r == "NULL" || r == "nullptr" ||
         ((v.kind == ValueKind::POINTER || r.rfind("0x", 0) == 0) && crix::is_null_address(crix::extract_hex_address(r)));
}

std::string address(const RuntimeValue &v) {
  if (crix::has_dap_error(v.raw_value) || nullish(v)) return "";
  const std::string a = crix::extract_hex_address(v.raw_value);
  return crix::is_null_address(a) ? "" : a;
}

bool as_int(const RuntimeValue &v, int64_t &out) {
  return v.kind == ValueKind::PRIMITIVE && crix::parse_strict_int64(v.raw_value, out);
}

// Wrappers with a single field (Rust Option/Box/Rc/RefCell, Go interfaces): the value inside.
const RuntimeValue &unwrap(const RuntimeValue &v) {
  const RuntimeValue *x = &v;
  for (int i = 0; i < 4 && x->kind != ValueKind::ARRAY && x->fields.size() == 1 &&
                  (x->fields[0].second.kind == ValueKind::STRUCT || x->fields[0].second.kind == ValueKind::POINTER);
       ++i)
    x = &x->fields[0].second;
  return *x;
}

// The element list of a container: the value itself, or its first array field
// (std::stack / queue / priority_queue adapters wrap a deque or vector).
const RuntimeValue *as_sequence(const RuntimeValue &v, int depth = 0) {
  if (v.kind == ValueKind::ARRAY) return &v;
  if (depth > 2) return nullptr;
  for (const auto &f : v.fields)
    if (const RuntimeValue *s = as_sequence(f.second, depth + 1)) return s;
  return nullptr;
}

// A string's characters as cells. Debuggers give a string as one quoted value
// ("abc", 'abc', 0x7ff.. "abc"); empty when `v` is not one.
RuntimeValue characters(const RuntimeValue &v) {
  RuntimeValue out;
  out.kind = ValueKind::ARRAY;
  if (v.kind == ValueKind::ARRAY) return out;
  const std::string &s = v.raw_value;
  size_t i = s.rfind("0x", 0) == 0 ? s.find(' ') : 0;
  if (i == std::string::npos) return out;
  if (i) ++i;
  if (i >= s.size() || (s[i] != '"' && s[i] != '\'')) return out;
  const char quote = s[i++];
  while (i < s.size() && s[i] != quote && out.elements.size() < 256) {
    size_t n = 1;
    if (s[i] == '\\') n = 2;
    else while (i + n < s.size() && (static_cast<unsigned char>(s[i + n]) & 0xC0) == 0x80) ++n;   // one UTF-8 character
    RuntimeValue c;
    c.kind = ValueKind::PRIMITIVE;
    c.type_name = "char";
    c.raw_value = s.substr(i, n);
    out.elements.push_back(std::move(c));
    i += n;
  }
  return out;
}

// "{2: 0, 7: 1}" -> "2: 0", "7: 1"; empty if the text is cut off or not that.
std::vector<std::string> python_entries(const RuntimeValue &v) {
  std::string s = v.raw_value;
  const size_t open = s.find('{');
  if (v.kind != ValueKind::ARRAY || open == std::string::npos || s.find("...") != std::string::npos) return {};
  const size_t close = s.rfind('}');
  if (close == std::string::npos || close < open) return {};
  std::vector<std::string> out;
  std::string cur;
  int depth = 0;
  char quote = 0;
  for (size_t i = open + 1; i < close; ++i) {
    const char c = s[i];
    if (quote) {
      if (c == '\\' && i + 1 < close) cur += s[i++];
      else if (c == quote) quote = 0;
    } else if (c == '\'' || c == '"') {
      quote = c;
    } else if (c == '(' || c == '[' || c == '{') {
      ++depth;
    } else if (c == ')' || c == ']' || c == '}') {
      --depth;
    } else if (c == ',' && depth == 0) {
      out.push_back(cur);
      cur.clear();
      while (i + 1 < close && s[i + 1] == ' ') ++i;
      continue;
    }
    cur += s[i];
  }
  if (!cur.empty()) out.push_back(cur);
  return out;
}

std::string payload(const Fields &fields) {
  for (const auto &f : fields) {
    if (f.second.kind != ValueKind::PRIMITIVE || nullish(f.second)) continue;
    const std::string s = f.second.to_string();
    const bool object = s[0] == '<' && s.find(" object at 0x") != std::string::npos;   // Python: a link, not a value
    if (!s.empty() && !object && !crix::has_dap_error(s)) return s;
  }
  return "";
}

// Fields that hold links: pointers / nested nodes, or a null in a link slot.
bool link_slot(const RuntimeValue &f) {
  return f.kind == ValueKind::POINTER || f.kind == ValueKind::STRUCT || nullish(f) ||
         f.type_name.find('*') != std::string::npos;
}

struct Builder {
  const StepRecord &step;
  const RenderPlan &plan;
  int var_index;
  bool follow_markers;
  StructureGraph g;
  std::unordered_map<std::string, std::vector<std::string>> labels_by_id;   // node id -> marker names
  std::unordered_set<std::string> visited;

  const std::string &name() const { return step.variables[static_cast<size_t>(var_index)].first; }

  // Markers targeting this structure, resolved to node ids (pointer address or index).
  void collect_markers() {
    labels_by_id[""].push_back(name());   // the root node carries the variable's own name
    for (int m : plan.markers_of(var_index)) {
      const auto &[mname, mval] = step.variables[static_cast<size_t>(m)];
      const std::string a = address(mval);
      int64_t k = 0;
      if (!a.empty()) labels_by_id[a].push_back(mname);
      else if (as_int(mval, k)) labels_by_id[std::to_string(k)].push_back(mname);
    }
  }

  StructureNode make_node(const std::string &id, const std::string &addr, const std::string &type,
                          const std::string &label, bool root) {
    StructureNode n;
    n.id = id;
    n.type = type;
    n.label = label.empty() ? id : label;
    auto add = [&](const std::string &key) {
      auto it = labels_by_id.find(key);
      if (it == labels_by_id.end()) return;
      for (const auto &l : it->second)
        if (std::find(n.pointer_labels.begin(), n.pointer_labels.end(), l) == n.pointer_labels.end())
          n.pointer_labels.push_back(l);
    };
    if (root) add("");
    if (!addr.empty()) add(addr);
    if (addr.empty() || addr != id) add(id);
    return n;
  }

  // Linked nodes (lists, trees, object graphs) reached through link fields.
  void walk(const std::string &id, const RuntimeValue &raw, int max_children, bool binary, int depth) {
    if (depth > 128 || visited.count(id) || g.nodes.size() > 512) return;
    visited.insert(id);
    const RuntimeValue &v = unwrap(raw);
    g.nodes.push_back(make_node(id, address(raw), v.type_name, payload(v.fields), depth == 0));
    int slot = 0;
    // A node may link elsewhere too (to its parent): then left and right go by their names.
    auto side_named = [](const std::string &f) { return crix::to_lower(f) == "left" ? 0 : crix::to_lower(f) == "right" ? 1 : -1; };
    const bool named = binary && std::count_if(v.fields.begin(), v.fields.end(), [&](const auto &f) { return side_named(f.first) >= 0; }) == 2;
    for (const auto &[fname, f] : v.fields) {
      if (named) {
        if (side_named(fname) < 0) continue;
        slot = side_named(fname);
      }
      if (slot >= max_children) break;
      if (f.kind == ValueKind::ARRAY && !binary) {   // children: [...]
        for (size_t i = 0; i < f.elements.size() && slot < max_children; ++i) {
          const std::string child = child_id(f.elements[i], id + "/" + fname + "[" + std::to_string(i) + "]");
          if (child.empty()) continue;
          g.edges.push_back({id, child, "[" + std::to_string(i) + "]", false});
          ++slot;
          walk(child, f.elements[i], max_children, binary, depth + 1);
        }
        continue;
      }
      if (!link_slot(f)) continue;
      const std::string side = binary ? (slot == 0 ? "left" : "right") : fname;
      ++slot;
      const std::string child = child_id(f, id + "/" + fname);
      if (child.empty()) continue;   // null link: keeps its slot (a lone right child stays right)
      g.edges.push_back({id, child, side, false});
      walk(child, f, max_children, binary, depth + 1);
    }
  }

  // Identity of a linked node: its address, else a path (debuggers that show objects inline).
  static std::string child_id(const RuntimeValue &v, const std::string &path) {
    if (nullish(v) || crix::has_dap_error(v.raw_value)) return "";
    const std::string a = address(v);
    if (!a.empty()) return a;
    const RuntimeValue &u = unwrap(v);
    return (u.kind == ValueKind::STRUCT && !u.fields.empty()) ? path : "";
  }

  void linked(const RuntimeValue &val, int max_children, bool binary) {
    const std::string root = address(val);
    walk(root.empty() ? name() : root, val, max_children, binary, 0);
    if (follow_markers) walk_markers(max_children, binary);
    // Cut at the limits: no links to what is not drawn.
    g.edges.erase(std::remove_if(g.edges.begin(), g.edges.end(), [&](const StructureEdge &e) { return !visited.count(e.to_id); }),
                  g.edges.end());
  }

  void walk_markers(int max_children, bool binary) {
    for (int m : plan.markers_of(var_index)) {
      const RuntimeValue &v = step.variables[static_cast<size_t>(m)].second;
      const std::string a = address(v);
      const size_t before = g.nodes.size();
      if (!a.empty() && !unwrap(v).fields.empty()) walk(a, v, max_children, binary, 1);
      for (size_t i = before; i < g.nodes.size(); ++i) g.nodes[i].marker_only = true;
    }
  }

  // Index-addressed cells with INDEX_MARKER cursors and a RANGE_BOUND window.
  void cells(const RuntimeValue &seq) {
    const size_t count = seq.elements.size();
    std::unordered_set<size_t> mutated;
    std::vector<int64_t> mutated_order;
    for (const auto &m : step.delta.array_mutations)
      if (m.variable_name == name() && mutated.insert(m.index).second) mutated_order.push_back(static_cast<int64_t>(m.index));
    if (mutated_order.size() == 2) {
      g.compare_a = mutated_order[0];
      g.compare_b = mutated_order[1];
    }
    std::unordered_set<std::string> moved(step.delta.modified_vars.begin(), step.delta.modified_vars.end());
    std::vector<int64_t> bounds, cursors;
    std::vector<std::string> bound_names;
    std::unordered_map<int64_t, std::vector<std::string>> at;
    for (int m : plan.markers_of(var_index)) {
      const auto &[mname, mval] = step.variables[static_cast<size_t>(m)];
      int64_t k = 0;
      if (!as_int(mval, k)) continue;
      const Display d = plan.vars[static_cast<size_t>(m)].display;
      if (d == Display::RANGE_BOUND && k >= -1 && k <= static_cast<int64_t>(count)) {
        bounds.push_back(k);
        bound_names.push_back(mname);
      }
      if (k < 0 || k >= static_cast<int64_t>(count)) continue;
      at[k].push_back(mname);
      if (d == Display::INDEX_MARKER) {
        cursors.push_back(k);
        if (g.focus_index == -1 || moved.count(mname)) g.focus_index = k;
      }
    }
    if (bounds.size() >= 2) {
      g.window_start = std::max<int64_t>(0, *std::min_element(bounds.begin(), bounds.end()));
      g.window_end = std::min<int64_t>(static_cast<int64_t>(count) - 1, *std::max_element(bounds.begin(), bounds.end()));
      const auto low = std::min_element(bounds.begin(), bounds.end());
      if (*low != *std::max_element(bounds.begin(), bounds.end())) g.window_low = bound_names[static_cast<size_t>(low - bounds.begin())];
    }
    if (g.compare_a == -1 && cursors.size() >= 2 && cursors[0] != cursors[1]) {
      g.compare_a = cursors[0];
      g.compare_b = cursors[1];
    }
    for (size_t i = 0; i < count; ++i) {
      StructureNode n;
      n.id = std::to_string(i);
      const std::string held = payload(unwrap(seq.elements[i]).fields);   // a queue of nodes shows their values
      n.label = held.empty() ? seq.elements[i].to_string() : held;
      n.type = "[" + std::to_string(i) + "]";
      n.is_mutated = mutated.count(i) > 0;
      auto it = at.find(static_cast<int64_t>(i));
      if (it != at.end()) n.pointer_labels = it->second;
      g.nodes.push_back(std::move(n));
    }
  }

  void grid(const RuntimeValue &val) {
    g.grid_rows = static_cast<int>(val.elements.size());
    g.grid_cols = 0;
    for (const auto &row : val.elements) g.grid_cols = std::max<int>(g.grid_cols, static_cast<int>(row.elements.size()));
    g.description = "Grid " + name() + " (" + std::to_string(g.grid_rows) + "x" + std::to_string(g.grid_cols) + ")";
    std::vector<std::pair<int64_t, std::string>> idx;   // INDEX_MARKERs in plan order: row, then column
    for (int m : plan.markers_of(var_index)) {
      int64_t k = 0;
      if (as_int(step.variables[static_cast<size_t>(m)].second, k)) idx.push_back({k, step.variables[static_cast<size_t>(m)].first});
    }
    if (idx.size() >= 2) {
      g.focus_row = idx[0].first;
      g.focus_col = idx[1].first;
      for (const auto &[value, marker] : idx) g.grid_markers.emplace_back(marker, value);
    }
    std::unordered_set<size_t> mutated_rows;
    for (const auto &m : step.delta.array_mutations)
      if (m.variable_name == name()) mutated_rows.insert(m.index);
    for (int r = 0; r < g.grid_rows; ++r) {
      for (int c = 0; c < g.grid_cols; ++c) {
        StructureNode n;
        n.id = std::to_string(r) + "," + std::to_string(c);
        n.type = "[" + std::to_string(r) + "][" + std::to_string(c) + "]";
        const auto &row = val.elements[static_cast<size_t>(r)];
        n.label = c < static_cast<int>(row.elements.size()) ? row.elements[static_cast<size_t>(c)].to_string() : "";
        n.is_mutated = mutated_rows.count(static_cast<size_t>(r)) > 0;
        if (r == g.focus_row && c == g.focus_col) n.pointer_labels = {idx[0].second + "," + idx[1].second};
        g.nodes.push_back(std::move(n));
      }
    }
  }

  // Array-backed heap: node i's children are 2i+1 and 2i+2.
  void heap(const RuntimeValue &seq) {
    cells(seq);
    for (size_t i = 0; i < g.nodes.size(); ++i) {
      for (size_t c : {2 * i + 1, 2 * i + 2})
        if (c < g.nodes.size()) g.edges.push_back({g.nodes[i].id, g.nodes[c].id, c == 2 * i + 1 ? "left" : "right", false});
    }
    if (!g.nodes.empty()) g.nodes[0].pointer_labels.insert(g.nodes[0].pointer_labels.begin(), name());
  }

  // Index-based graphs: adjacency lists ([[1,2],[0]] / {0: [1, 2]}), edge lists ([[0,1],[1,2]]
  // with an int pair per row), adjacency matrices (square 0/1). Object graphs walk links.
  void graph(const RuntimeValue &val) {
    const RuntimeValue &v = unwrap(val);
    std::vector<std::pair<std::string, const RuntimeValue *>> rows;
    if (v.kind == ValueKind::ARRAY)
      for (size_t i = 0; i < v.elements.size(); ++i) rows.push_back({std::to_string(i), &v.elements[i]});
    else
      for (const auto &f : v.fields)
        if (f.second.kind == ValueKind::ARRAY) rows.push_back({f.first, &f.second});
    const bool index_rows = !rows.empty() && std::all_of(rows.begin(), rows.end(), [](const auto &r) {
      return std::all_of(r.second->elements.begin(), r.second->elements.end(), [](const RuntimeValue &e) {
        int64_t k;
        return as_int(e, k);
      });
    });
    if (!index_rows) {
      linked(val, 64, false);
      return;
    }
    const size_t n = rows.size();
    const bool matrix = n > 1 && std::all_of(rows.begin(), rows.end(), [&](const auto &r) {
      return r.second->elements.size() == n &&
             std::all_of(r.second->elements.begin(), r.second->elements.end(),
                         [](const RuntimeValue &e) { return e.raw_value == "0" || e.raw_value == "1"; });
    });
    std::vector<std::string> ids;
    for (const auto &r : rows) ids.push_back(r.first);
    std::unordered_set<std::string> known(ids.begin(), ids.end());
    for (size_t i = 0; i < rows.size(); ++i) {
      const auto &elems = rows[i].second->elements;
      for (size_t j = 0; j < elems.size(); ++j) {
        if (matrix) {
          if (elems[j].raw_value == "1") g.edges.push_back({ids[i], ids[j], "", false});
        } else {
          const std::string to = elems[j].raw_value;
          if (!known.count(to)) { known.insert(to); ids.push_back(to); }
          g.edges.push_back({ids[i], to, "", false});
        }
      }
    }
    for (const auto &id : ids) g.nodes.push_back(make_node(id, "", "", id, false));
  }

  void entries(const RuntimeValue &val) {
    const RuntimeValue &v = unwrap(val);
    // Python's debugger lists int keys as positions; the text has the keys.
    if (const std::vector<std::string> parts = python_entries(v); parts.size() == v.elements.size() && !parts.empty()) {
      for (size_t i = 0; i < parts.size(); ++i) {
        StructureNode n;
        n.id = "[" + std::to_string(i) + "]";
        n.label = parts[i];
        g.nodes.push_back(std::move(n));
      }
      return;
    }
    auto entry = [&](const std::string &key, const RuntimeValue &e) {
      StructureNode n;
      n.id = key;
      const RuntimeValue &u = unwrap(e);
      if (u.kind == ValueKind::STRUCT && u.fields.size() == 2)   // pair / tuple / map entry
        n.label = u.fields[0].second.to_string() + ": " + u.fields[1].second.to_string();
      else
        n.label = key.rfind("[", 0) == 0 || std::all_of(key.begin(), key.end(), ::isdigit) ? e.to_string()
                                                                                            : key + ": " + e.to_string();
      g.nodes.push_back(std::move(n));
    };
    if (v.kind == ValueKind::ARRAY)
      for (size_t i = 0; i < v.elements.size(); ++i) entry("[" + std::to_string(i) + "]", v.elements[i]);
    else
      for (const auto &f : v.fields) entry(f.first, f.second);
  }
};

}  // namespace

StructureGraph build_structure_graph(const StepRecord &step, const RenderPlan &plan, int var_index,
                                     bool follow_markers) {
  Builder b{step, plan, var_index, follow_markers, {}, {}, {}};
  if (var_index < 0 || static_cast<size_t>(var_index) >= step.variables.size()) return b.g;
  const Layout layout = static_cast<size_t>(var_index) < plan.vars.size() ? plan.vars[static_cast<size_t>(var_index)].layout
                                                                         : Layout::SCALAR;
  b.g.layout = layout;
  const std::string &name = step.variables[static_cast<size_t>(var_index)].first;
  const RuntimeValue &val = step.variables[static_cast<size_t>(var_index)].second;
  b.collect_markers();
  const RuntimeValue text = characters(val);
  const RuntimeValue *seq = text.elements.empty() ? as_sequence(val) : &text;
  switch (layout) {
    case Layout::LINKED_LIST:
      b.g.description = "Linked list " + name;
      b.linked(val, 2, false);
      break;
    case Layout::BINARY_TREE:
      b.g.description = "Binary tree " + name;
      b.linked(val, 2, true);
      break;
    case Layout::NARY_TREE:
      b.g.description = "Tree " + name;
      b.linked(val, 64, false);
      break;
    case Layout::GRAPH:
      b.g.description = "Graph " + name;
      b.graph(val);
      break;
    case Layout::GRID:
      if (seq && !seq->elements.empty() && seq->elements[0].kind == ValueKind::ARRAY) b.grid(*seq);
      else if (seq) { b.g.layout = Layout::ARRAY; b.cells(*seq); }
      break;
    case Layout::HEAP:
      b.g.description = "Heap " + name;
      if (seq) b.heap(*seq);
      break;
    case Layout::MAP_SET:
      b.g.description = "Map / set " + name;
      b.entries(val);
      break;
    case Layout::ARRAY:
    case Layout::STACK:
    case Layout::QUEUE:
      b.g.description = std::string(layout == Layout::STACK ? "Stack " : layout == Layout::QUEUE ? "Queue " : "Array ") + name;
      if (seq) b.cells(*seq);
      break;
    case Layout::SCALAR: {
      StructureNode n;
      n.id = name;
      n.label = val.to_string();
      n.type = val.type_name;
      b.g.nodes.push_back(std::move(n));
      break;
    }
  }
  return b.g;
}
