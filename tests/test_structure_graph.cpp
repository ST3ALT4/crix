// The drawn graph of a structure in unusual shapes: empty, cut off, cyclic,
// ragged, huge, unreadable. What is drawn must match the value or be nothing.
#include "check.h"
#include "common/display_text.h"
#include "visualizer/structure_graph.h"
#include "visualizer/trace_visual_adapter.h"

#include <algorithm>
#include <set>

namespace {

RuntimeValue prim(const std::string &v, const std::string &type = "int") {
  RuntimeValue r;
  r.type_name = type;
  r.raw_value = v;
  return r;
}

RuntimeValue list(std::vector<RuntimeValue> xs, const std::string &type = "list") {
  RuntimeValue r;
  r.kind = ValueKind::ARRAY;
  r.type_name = type;
  r.elements = std::move(xs);
  return r;
}

RuntimeValue ints(const std::vector<int> &xs) {
  RuntimeValue r = list({});
  for (int x : xs) r.elements.push_back(prim(std::to_string(x)));
  return r;
}

RuntimeValue null() {
  RuntimeValue r = prim("0x0000000000000000", "ListNode *");
  r.kind = ValueKind::POINTER;
  return r;
}

RuntimeValue node(const std::string &addr, const std::string &val, std::vector<std::pair<std::string, RuntimeValue>> links) {
  RuntimeValue r;
  r.kind = ValueKind::STRUCT;
  r.type_name = "Node *";
  r.raw_value = addr;
  r.fields = {{"val", prim(val)}};
  for (auto &l : links) r.fields.push_back(std::move(l));
  return r;
}

RuntimeValue record(std::vector<std::pair<std::string, RuntimeValue>> fields, const std::string &type = "") {
  RuntimeValue r;
  r.kind = ValueKind::STRUCT;
  r.type_name = type;
  r.fields = std::move(fields);
  return r;
}

struct Marker {
  const char *name;
  RuntimeValue value;
  Display display;
};

// The graph of one structure `x`, with markers on it.
StructureGraph draw(Layout layout, const RuntimeValue &v, const std::vector<Marker> &markers = {}, bool follow = false) {
  StepRecord s;
  RenderPlan p;
  s.variables = {{"x", v}};
  p.vars = {{"x", layout, Display::STRUCTURE}};
  p.primary = 0;
  for (const Marker &m : markers) {
    s.variables.push_back({m.name, m.value});
    p.vars.push_back({m.name, Layout::SCALAR, m.display, 0});
  }
  return build_structure_graph(s, p, 0, follow);
}

// Every edge joins two drawn nodes and no id is used twice.
bool sound(const StructureGraph &g) {
  std::set<std::string> ids;
  for (const auto &n : g.nodes)
    if (!ids.insert(n.id).second) return false;
  return std::all_of(g.edges.begin(), g.edges.end(), [&](const StructureEdge &e) { return ids.count(e.from_id) && ids.count(e.to_id); });
}

int test_any_value_any_layout() {
  const RuntimeValue bad = prim("<read memory from 0x10 failed>");
  RuntimeValue one_field;
  one_field.kind = ValueKind::STRUCT;
  one_field.fields = {{"a", null()}};
  const std::vector<RuntimeValue> values = {
      RuntimeValue(), prim(""), prim("0x"), prim("\""), prim("'\\"), prim("0x7ff \"ab"), prim("None"), null(), bad, list({}), list({list({})}),
      list({bad}), list({null(), null()}), list({ints({1}), prim("7")}), ints({1, 2, 3}), one_field, node("0x1", "1", {}), node("", "1", {{"next", null()}}),
      list({ints({0, 1}), ints({})}), list({RuntimeValue()})};
  for (Layout l : {Layout::SCALAR, Layout::ARRAY, Layout::GRID, Layout::LINKED_LIST, Layout::BINARY_TREE, Layout::NARY_TREE, Layout::GRAPH,
                   Layout::HEAP, Layout::STACK, Layout::QUEUE, Layout::MAP_SET})
    for (size_t i = 0; i < values.size(); ++i)
      for (const RuntimeValue &m : {prim("0"), prim("-1"), prim("99999999999999999999"), bad, null()}) {
        const StructureGraph g = draw(l, values[i], {{"i", m, Display::INDEX_MARKER}, {"r", m, Display::RANGE_BOUND}, {"n", m, Display::NODE_MARKER}}, true);
        if (!sound(g)) std::cerr << "  layout " << layout_name(l) << ", value " << i << ", marker " << m.raw_value << "\n";
        CHECK(sound(g));
      }
  // out of range: nothing
  CHECK(build_structure_graph(StepRecord(), RenderPlan(), 0).nodes.empty() && build_structure_graph(StepRecord(), RenderPlan(), -1).nodes.empty());
  return 0;
}

int test_linked() {
  // a cycle ends: 1 -> 2 -> 1
  StructureGraph g = draw(Layout::LINKED_LIST, node("0x1", "1", {{"next", node("0x2", "2", {{"next", node("0x1", "1", {})}})}}));
  CHECK(g.nodes.size() == 2 && g.edges.size() == 2 && g.edges[1].to_id == "0x1" && sound(g));
  // a node that is its own next
  g = draw(Layout::LINKED_LIST, node("0x1", "1", {{"next", node("0x1", "1", {})}}));
  CHECK(g.nodes.size() == 1 && g.edges.size() == 1 && sound(g));
  // longer than the limit: cut, and no link to what is not drawn
  RuntimeValue longer = null();
  for (int i = 200; i > 0; --i) longer = node("0x" + std::to_string(i), std::to_string(i), {{"next", longer}});
  g = draw(Layout::LINKED_LIST, longer);
  CHECK(g.nodes.size() > 100 && g.nodes.size() < 200 && sound(g));
  // more children than fit
  RuntimeValue wide = node("0x1", "1", {{"children", list({})}});
  for (int i = 0; i < 600; ++i) wide.fields[1].second.elements.push_back(node("0xa" + std::to_string(1000 + i), "0", {{"children", list({})}}));
  CHECK(sound(draw(Layout::NARY_TREE, wide)));
  // a value of 0 is a label, a node without one gets its id
  CHECK(draw(Layout::LINKED_LIST, node("0x1", "0", {{"next", null()}})).nodes[0].label == "0");
  RuntimeValue bare = node("0x1", "1", {{"next", null()}});
  bare.fields.erase(bare.fields.begin());
  bare.fields.push_back({"prev", null()});
  CHECK(draw(Layout::LINKED_LIST, bare).nodes[0].label == "0x1");
  // both children of a tree may be the same node
  const RuntimeValue shared = node("0x2", "2", {});
  g = draw(Layout::BINARY_TREE, node("0x1", "1", {{"left", shared}, {"right", shared}}));
  CHECK(g.nodes.size() == 2 && g.edges.size() == 2 && g.edges[0].label == "left" && g.edges[1].label == "right");
  // several markers on one node, none on null
  g = draw(Layout::LINKED_LIST, node("0x1", "1", {{"next", null()}}),
           {{"slow", node("0x1", "1", {}), Display::NODE_MARKER}, {"fast", node("0x1", "1", {}), Display::NODE_MARKER}, {"prev", null(), Display::NODE_MARKER}});
  CHECK((g.nodes[0].pointer_labels == std::vector<std::string>{"x", "slow", "fast"}));
  return 0;
}

int test_cells() {
  // characters, escapes and UTF-8 each fill one cell
  StructureGraph g = draw(Layout::ARRAY, prim("\"aé\\n😀\"", "str"), {{"i", prim("3"), Display::INDEX_MARKER}});
  CHECK(g.nodes.size() == 4 && g.nodes[1].label == "é" && g.nodes[2].label == "\\n" && g.nodes[3].label == "😀" && g.focus_index == 3);
  CHECK(draw(Layout::ARRAY, prim("''", "str")).nodes.empty());
  CHECK(draw(Layout::ARRAY, prim("0x7f10 \"ab\"", "char *")).nodes.size() == 2);
  CHECK(draw(Layout::ARRAY, prim("\"it's\"", "str")).nodes.size() == 4);   // the other quote does not end it

  // markers outside the array: no cursor; a bound may stand one past either end
  const RuntimeValue xs = ints({5, 6, 7});
  for (const char *k : {"-1", "3", "100"}) {
    g = draw(Layout::ARRAY, xs, {{"i", prim(k), Display::INDEX_MARKER}});
    CHECK(g.focus_index == -1);
    for (const auto &n : g.nodes) CHECK(n.pointer_labels.empty());
  }
  g = draw(Layout::ARRAY, xs, {{"lo", prim("-1"), Display::RANGE_BOUND}, {"hi", prim("3"), Display::RANGE_BOUND}});
  CHECK(g.window_start == 0 && g.window_end == 2);
  g = draw(Layout::ARRAY, xs, {{"lo", prim("0"), Display::RANGE_BOUND}, {"hi", prim("77"), Display::RANGE_BOUND}});
  CHECK(g.window_start == -1);   // garbage is no bound
  CHECK(draw(Layout::ARRAY, xs, {{"lo", prim("1"), Display::RANGE_BOUND}}).window_start == -1);   // nor is one a range
  // two cursors are compared, unless they meet
  g = draw(Layout::ARRAY, xs, {{"i", prim("0"), Display::INDEX_MARKER}, {"j", prim("2"), Display::INDEX_MARKER}});
  CHECK(g.compare_a == 0 && g.compare_b == 2);
  g = draw(Layout::ARRAY, xs, {{"i", prim("1"), Display::INDEX_MARKER}, {"j", prim("1"), Display::INDEX_MARKER}});
  CHECK(g.compare_a == -1 && (g.nodes[1].pointer_labels == std::vector<std::string>{"i", "j"}));

  // heaps of one and two
  CHECK(draw(Layout::HEAP, ints({})).nodes.empty() && draw(Layout::HEAP, ints({1})).edges.empty());
  CHECK(draw(Layout::HEAP, ints({1, 2})).edges.size() == 1);
  // a queue of nodes shows their values
  CHECK(draw(Layout::QUEUE, list({node("0x1", "42", {})})).nodes[0].label == "42");
  return 0;
}

int test_grids_and_graphs() {
  StructureGraph g = draw(Layout::GRID, list({ints({1, 2, 3}), ints({}), ints({4})}));   // ragged
  CHECK(g.grid_rows == 3 && g.grid_cols == 3 && g.nodes.size() == 9 && g.nodes[2].label == "3" && g.nodes[3].label.empty() && g.nodes[7].label.empty());
  g = draw(Layout::GRID, list({ints({1, 2})}), {{"r", prim("5"), Display::INDEX_MARKER}, {"c", prim("0"), Display::INDEX_MARKER}});
  for (const auto &n : g.nodes) CHECK(n.pointer_labels.empty());   // off the grid
  CHECK(draw(Layout::GRID, ints({1, 2})).layout == Layout::ARRAY);   // one row only
  CHECK(draw(Layout::GRID, list({})).nodes.empty());

  // adjacency lists: nodes that lead nowhere, unknown targets, loops to itself, repeated links
  g = draw(Layout::GRAPH, list({ints({1, 1}), ints({1}), ints({}), ints({7})}));
  CHECK(sound(g) && g.nodes.size() == 5 && g.nodes[4].id == "7" && g.edges.size() == 4);
  // a 0/1 matrix is not a neighbour list
  g = draw(Layout::GRAPH, list({ints({0, 1, 0}), ints({1, 0, 0}), ints({0, 0, 0})}));
  CHECK(g.edges.size() == 2 && g.nodes.size() == 3);
  return 0;
}

// Pairs and tuples read the same in every language, wherever they are.
int test_tuples() {
  const RuntimeValue cpp = record({{"first", prim("10")}, {"second", prim("0")}}, "std::pair<int, int>");
  const std::vector<RuntimeValue> same = {cpp, list({prim("10"), prim("0")}, "std::tuple<int, int>"), list({prim("10"), prim("0")}, "tuple"),
                                          list({prim("10"), prim("0")}, "(i32, i32)")};
  for (const RuntimeValue &t : same) {
    CHECK(crix::is_tuple(t) && crix::display_text(t) == "(10, 0)");
    for (Layout l : {Layout::ARRAY, Layout::STACK, Layout::QUEUE, Layout::HEAP}) CHECK(draw(l, list({t})).nodes[0].label == "(10, 0)");
    CHECK(draw(Layout::GRID, list({list({t, t}), list({t})})).nodes[1].label == "(10, 0)");
    CHECK(draw(Layout::MAP_SET, list({t}, "std::set<std::pair<int, int> >")).nodes[0].label == "(10, 0)");
    CHECK(draw(Layout::MAP_SET, list({record({{"first", prim("7")}, {"second", t}})}, "std::map<int, std::pair<int, int> >")).nodes[0].label == "7: (10, 0)");
    CHECK(crix::display_text(list({t, prim("5")}, "tuple")) == "((10, 0), 5)" && crix::display_text(list({t, t})) == "[(10, 0), (10, 0)]");
    CHECK(crix::display_text(list({t}, "core::cmp::Reverse<(i32, i32)>")) == "(10, 0)");
  }
  // characters in a tuple do not make it a text
  CHECK(crix::display_text(list({prim("1"), prim("'c'", "char")}, "std::tuple<int, char>")) == "(1, 'c')");
  // a node in a pair shows its value, a null one is null
  CHECK(crix::display_text(record({{"first", node("0x1", "4", {{"next", null()}})}, {"second", prim("2")}})) == "(4, 2)");
  CHECK(crix::display_text(record({{"first", null()}, {"second", prim("2")}})) == "(null, 2)");
  // plain structs in full; nodes, lists and single values as before
  CHECK(crix::display_text(record({{"x", prim("1")}, {"y", prim("2")}}, "P")) == "{x: 1, y: 2}");
  CHECK(crix::display_text(record({{"val", prim("1")}, {"next", null()}}, "Node")) == "1");
  CHECK(crix::display_text(node("0x1", "42", {})) == "42" && crix::display_text(ints({1, 2})) == "[1, 2]" && crix::display_text(prim("3")) == "3");
  CHECK(crix::display_text(list({}, "tuple")) == "()");

  // the old value of a cell is written like the new one
  StepRecord before, now;
  before.variables = {{"q", list({cpp})}, {"m", list({cpp}, "std::map<int, int>")}};
  now = before;
  for (auto &v : now.variables) v.second.elements[0].fields[1].second = prim("9");
  const StepDelta d = compute_delta(before, now);
  CHECK(d.array_mutations.size() == 2 && d.array_mutations[0].prev_value == "(10, 0)" && d.array_mutations[0].curr_value == "(10, 9)");
  CHECK(d.array_mutations[1].prev_value == "10: 0" && d.array_mutations[1].curr_value == "10: 9");
  return 0;
}

int test_entries() {
  auto labels = [](const std::string &text, size_t n, const std::string &type = "dict") {
    RuntimeValue d = list(std::vector<RuntimeValue>(n, prim("0")), type);
    d.raw_value = text;
    std::vector<std::string> out;
    for (const auto &x : draw(Layout::MAP_SET, d).nodes) out.push_back(x.label);
    return out;
  };
  using V = std::vector<std::string>;
  CHECK((labels("{1: [2, 3], 'a, b': (4, 5)}", 2) == V{"1: [2, 3]", "'a, b': (4, 5)"}));
  CHECK((labels("{'}': 1, '\\'': 2}", 2) == V{"'}': 1", "'\\'': 2"}));
  CHECK((labels("defaultdict(<class 'list'>, {1: 2})", 1) == V{"1: 2"}));
  CHECK((labels("{3, 4}", 2, "set") == V{"3", "4"}));
  CHECK(labels("{}", 0).empty());
  CHECK((labels("{1: 2, 3: 4, ...}", 2) == V{"0", "0"}));   // cut off: the values the debugger lists
  CHECK((labels("{1: 2}", 3) == V{"0", "0", "0"}));        // does not fit the values either
  // C++ map entries are pairs
  RuntimeValue pair;
  pair.kind = ValueKind::STRUCT;
  pair.fields = {{"first", prim("7")}, {"second", prim("1")}};
  CHECK(draw(Layout::MAP_SET, list({pair})).nodes[0].label == "7: 1");
  return 0;
}

int test_scene() {
  CHECK(build_visual_scene(StepRecord(), RenderPlan()).is_empty);
  // every structure is drawn, the main one first
  StepRecord s;
  RenderPlan p;
  for (const char *n : {"a", "b", "c", "d", "e", "f"}) {
    s.variables.push_back({n, ints({1})});
    p.vars.push_back({n, Layout::ARRAY, Display::STRUCTURE});
  }
  p.primary = 2;
  const VisualScene v = build_visual_scene(s, p);
  CHECK(v.title == "c" && v.companions.size() == 5 && v.companions[0].title == "a" && v.companions[4].title == "f");
  // hidden values stay hidden; a marker whose structure is not drawn is a watch
  s.variables = {{"h", prim("1")}, {"i", prim("2")}, {"xs", ints({1, 2})}};
  p.vars = {{"h", Layout::SCALAR, Display::HIDE}, {"i", Layout::SCALAR, Display::INDEX_MARKER, -1}, {"xs", Layout::ARRAY, Display::STRUCTURE}};
  p.primary = 2;
  const VisualScene w = build_visual_scene(s, p);
  CHECK(w.watches.size() == 1 && w.watches[0].name == "i");
  // a cell that was just added or removed has its old value; one past the end is not drawn
  s.delta.array_mutations = {{"xs", 1, "<none>", "2"}, {"xs", 5, "9", "<none>"}, {"other", 0, "3", "4"}};
  const VisualScene m = build_visual_scene(s, p);
  CHECK(m.nodes.size() == 2 && !m.nodes[0].is_mutated && m.nodes[1].is_mutated && m.nodes[1].prev_value == "<none>");
  return 0;
}

}  // namespace

int run_structure_graph_tests() {
  if (test_any_value_any_layout() || test_linked() || test_cells() || test_grids_and_graphs() || test_tuples() || test_entries() || test_scene()) return 1;
  std::cout << "  structure graph: all checks passed\n";
  return 0;
}
