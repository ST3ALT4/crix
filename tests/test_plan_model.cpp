// Render-plan side: refusal without a model, plan helpers, the structure
// graphs each layout draws, and the model inputs' invariants. The model's
// numbers are checked against PyTorch in model/plan/test_parity.py.
#include "check.h"
#include "model/plan_features.h"
#include "model/plan_model.h"
#include "runtime/trace_pipeline.h"
#include "visualizer/structure_graph.h"

#include <algorithm>
#include <iostream>

namespace {

RuntimeValue prim(const std::string &v, const std::string &type = "int") {
  RuntimeValue r;
  r.kind = ValueKind::PRIMITIVE;
  r.type_name = type;
  r.raw_value = v;
  return r;
}

RuntimeValue array(std::initializer_list<int> xs) {
  RuntimeValue r;
  r.kind = ValueKind::ARRAY;
  r.type_name = "int[]";
  for (int x : xs) r.elements.push_back(prim(std::to_string(x)));
  return r;
}

// Python-style objects: inline fields, address only in the repr.
RuntimeValue tree_node(const std::string &addr, int val, RuntimeValue left, RuntimeValue right) {
  RuntimeValue r;
  r.kind = ValueKind::STRUCT;
  r.type_name = "TreeNode";
  r.raw_value = "<TreeNode object at " + addr + ">";
  r.fields = {{"val", prim(std::to_string(val))}, {"left", std::move(left)}, {"right", std::move(right)}};
  return r;
}

RuntimeValue none() { return prim("None", "NoneType"); }

}  // namespace

int run_plan_model_tests() {
  std::cout << "[Test] Running render-plan tests...\n";

  // ── No model, no run ──────────────────────────────────────────────────────
  {
    PlanModel m;
    std::string err;
    CHECK(!m.load("/nonexistent/crix-model", err));
    CHECK(!m.loaded() && err.find("plan.json") != std::string::npos);
    TracePipelineConfig cfg;
    cfg.source_path = "model/data/real_programs/hello.c";
    TracePipelineResult res = run_trace_pipeline(cfg);
    CHECK(res.failure == TracePipelineResult::Failure::MODEL);
  }

  // ── Plan helpers ──────────────────────────────────────────────────────────
  RenderPlan plan;
  plan.vars = {{"nums", Layout::ARRAY, Display::STRUCTURE, -1, 0.5f},
               {"lo", Layout::SCALAR, Display::RANGE_BOUND, 0},
               {"hi", Layout::SCALAR, Display::RANGE_BOUND, 0},
               {"i", Layout::SCALAR, Display::INDEX_MARKER, 0},
               {"seen", Layout::MAP_SET, Display::STRUCTURE, -1, 2.0f},
               {"ans", Layout::SCALAR, Display::WATCH}};
  plan.primary = 0;
  CHECK((plan.structures() == std::vector<int>{0, 4}));   // primary first
  CHECK((plan.markers_of(0) == std::vector<int>{1, 2, 3}));
  CHECK(plan.find("seen") && plan.find("seen")->layout == Layout::MAP_SET);

  // ── Types that leave no doubt ─────────────────────────────────────────────
  {
    ExecutionTrace t;
    t.steps.resize(1);
    t.steps[0].function_name = "f";
    RuntimeValue node = tree_node("0x1", 1, none(), none());
    node.fields = {{"val", prim("1")}, {"children", array({})}};
    node.fields[1].second.elements = {tree_node("0x2", 2, none(), none())};
    t.steps[0].variables = {{"m", prim("{}", "std::map<int, int>")}, {"g", prim("{}", "std::map<int, std::vector<int>>")}, {"v", array({1})}, {"root", node},
                            {"other", tree_node("0x3", 1, none(), none())}, {"k", prim("{}", "std::map<int, int>")}};
    std::vector<FunctionPlan> f(1);
    f[0].function = "f";
    f[0].vars = {{"m", Layout::ARRAY, Display::STRUCTURE, -1, 0.5f}, {"g", Layout::GRAPH, Display::STRUCTURE, -1, 0.5f}, {"v", Layout::STACK, Display::STRUCTURE, -1, 0.5f},
                 {"root", Layout::BINARY_TREE, Display::STRUCTURE, -1, 0.5f}, {"k", Layout::SCALAR, Display::HIDE}};
    settle_layouts(t, f);
    std::vector<Layout> got;
    for (const VarPlan &v : f[0].vars) got.push_back(v.layout);
    CHECK((got == std::vector<Layout>{Layout::MAP_SET, Layout::GRAPH, Layout::STACK, Layout::NARY_TREE, Layout::SCALAR}));
  }

  // ── Array: range window and cursor from markers ──────────────────────────
  StepRecord step;
  step.variables = {{"nums", array({4, 8, 15, 16, 23})}, {"lo", prim("1")}, {"hi", prim("3")}, {"i", prim("2")},
                    {"seen", array({})}, {"ans", prim("0")}};
  {
    StructureGraph g = build_structure_graph(step, plan, 0);
    CHECK(g.layout == Layout::ARRAY && g.nodes.size() == 5);
    CHECK(g.window_start == 1 && g.window_end == 3 && g.focus_index == 2);
    CHECK((g.nodes[2].pointer_labels == std::vector<std::string>{"i"}));
  }

  // ── List cut after its head: the markers still lead to the rest ──────────
  {
    auto node = [&](const std::string &addr, const std::string &val, const RuntimeValue &next) {
      RuntimeValue n;
      n.kind = ValueKind::STRUCT;
      n.type_name = "ListNode *";
      n.raw_value = addr;
      n.fields = {{"val", prim(val)}, {"next", next}};
      return n;
    };
    RuntimeValue null;
    null.kind = ValueKind::POINTER;
    null.raw_value = "0x0";
    RenderPlan lp;
    lp.vars = {{"head", Layout::LINKED_LIST, Display::STRUCTURE}, {"cur", Layout::SCALAR, Display::NODE_MARKER, 0}};
    StepRecord ls;
    ls.variables = {{"head", node("0x10", "1", null)}, {"cur", node("0x20", "2", node("0x30", "3", null))}};
    CHECK(build_structure_graph(ls, lp, 0).nodes.size() == 1);
    StructureGraph g = build_structure_graph(ls, lp, 0, true);
    CHECK(g.nodes.size() == 3 && g.edges.size() == 1);
    CHECK(!g.nodes[0].marker_only && g.nodes[1].marker_only && g.nodes[2].marker_only);
    CHECK((g.nodes[1].pointer_labels == std::vector<std::string>{"cur"}));
  }

  // ── Heap: implicit tree over the array ────────────────────────────────────
  {
    RenderPlan hp;
    hp.vars = {{"h", Layout::HEAP, Display::STRUCTURE}};
    StepRecord hs;
    hs.variables = {{"h", array({1, 3, 2, 7, 4})}};
    StructureGraph g = build_structure_graph(hs, hp, 0);
    CHECK(g.nodes.size() == 5 && g.edges.size() == 4);
    CHECK(g.edges[0].from_id == "0" && g.edges[0].to_id == "1" && g.edges[0].label == "left");
  }

  // ── Binary tree with a lone right child, node markers by address ─────────
  {
    RuntimeValue leaf = tree_node("0x30", 3, none(), none());
    RuntimeValue root = tree_node("0x10", 1, none(), leaf);
    RenderPlan tp;
    tp.vars = {{"root", Layout::BINARY_TREE, Display::STRUCTURE}, {"cur", Layout::BINARY_TREE, Display::NODE_MARKER, 0}};
    StepRecord ts;
    ts.variables = {{"root", root}, {"cur", leaf}};
    StructureGraph g = build_structure_graph(ts, tp, 0);
    CHECK(g.nodes.size() == 2 && g.edges.size() == 1);
    CHECK(g.edges[0].label == "right");                    // a null left keeps its slot
    CHECK(g.nodes[0].label == "1" && g.nodes[1].label == "3");
    CHECK((g.nodes[0].pointer_labels == std::vector<std::string>{"root"}));
    CHECK((g.nodes[1].pointer_labels == std::vector<std::string>{"cur"}));
  }

  // ── Graph from an adjacency list; grid cell from two index markers ───────
  {
    RuntimeValue adj;
    adj.kind = ValueKind::ARRAY;
    adj.elements = {array({1, 2}), array({2}), array({})};
    RenderPlan gp;
    gp.vars = {{"adj", Layout::GRAPH, Display::STRUCTURE}, {"u", Layout::SCALAR, Display::NODE_MARKER, 0}};
    StepRecord gs;
    gs.variables = {{"adj", adj}, {"u", prim("2")}};
    StructureGraph g = build_structure_graph(gs, gp, 0);
    CHECK(g.nodes.size() == 3 && g.edges.size() == 3);
    auto n2 = std::find_if(g.nodes.begin(), g.nodes.end(), [](const StructureNode &n) { return n.id == "2"; });
    CHECK(n2 != g.nodes.end() && (n2->pointer_labels == std::vector<std::string>{"u"}));

    RenderPlan cp;
    cp.vars = {{"grid", Layout::GRID, Display::STRUCTURE}, {"r", Layout::SCALAR, Display::INDEX_MARKER, 0},
               {"c", Layout::SCALAR, Display::INDEX_MARKER, 0}};
    StepRecord cs;
    cs.variables = {{"grid", adj}, {"r", prim("0")}, {"c", prim("1")}};
    adj.elements = {array({1, 0}), array({0, 1})};
    cs.variables[0].second = adj;
    StructureGraph cg = build_structure_graph(cs, cp, 0);
    CHECK(cg.grid_rows == 2 && cg.grid_cols == 2 && cg.focus_row == 0 && cg.focus_col == 1);
  }

  // ── Model inputs: names never reach the model ────────────────────────────
  {
    auto inputs = [&](const std::string &list, const std::string &at) {
      ExecutionTrace t;
      StepRecord s;
      s.function_name = "f";
      s.variables = {{list, array({4, 5})}, {at, prim("1")}};
      s.variables[0].second.type_name = "std::vector<int>";
      t.steps = {s, s};
      t.steps[1].variables[1].second = prim("0");
      return plan::function_inputs(t, std::vector<facts::StepFacts>(2));
    };
    const auto a = inputs("nums", "i"), b = inputs("root", "stack");
    CHECK(a.size() == 1 && b.size() == 1 && a[0].V == 2 && a[0].S == 2);
    CHECK(a[0].var_type == b[0].var_type && a[0].snap_cat == b[0].snap_cat && a[0].var_flags == b[0].var_flags);
    CHECK(a[0].var_type[0] != plan::LEX_PAD);   // the type is read
  }

  // ── Decoding: one plan per function, valid combinations only ─────────────
  {
    // insert(node, key), called by main, which owns `root`
    plan::FunctionInput mi, ii;
    mi.function = "main";
    mi.names = {"root", "n"};
    mi.var_function = {"main", "main"};
    mi.V = 2;
    mi.var_own = {1, 1};
    ii.function = "insert";
    ii.names = {"node", "key", "root"};
    ii.var_function = {"insert", "insert", "main"};
    ii.V = 3;
    ii.var_own = {1, 1, 0};
    auto logits = [](int V) {
      PlanLogits l;
      l.layout.assign(static_cast<size_t>(V * NUM_LAYOUTS), 0.0f);
      l.display.assign(static_cast<size_t>(V * NUM_DISPLAYS), 0.0f);
      l.target.assign(static_cast<size_t>(V * (V + 1)), 0.0f);
      l.primary.assign(static_cast<size_t>(V), 0.0f);
      return l;
    };
    auto at = [](std::vector<float> &v, int row, int cols, int col) -> float & {
      return v[static_cast<size_t>(row * cols + col)];
    };
    const int TREE = static_cast<int>(Layout::BINARY_TREE), STRUCT = static_cast<int>(Display::STRUCTURE),
              NODE = static_cast<int>(Display::NODE_MARKER), INDEX = static_cast<int>(Display::INDEX_MARKER);
    PlanLogits ml = logits(2), il = logits(3);
    at(ml.layout, 0, NUM_LAYOUTS, TREE) = 9;
    at(ml.display, 0, NUM_DISPLAYS, STRUCT) = 9;
    at(ml.layout, 1, NUM_LAYOUTS, 0) = 9;             // SCALAR, yet STRUCTURE scores best: must not come out
    at(ml.display, 1, NUM_DISPLAYS, STRUCT) = 9;
    at(ml.primary, 1, 1, 0) = 9;
    at(il.layout, 0, NUM_LAYOUTS, TREE) = 9;
    at(il.display, 0, NUM_DISPLAYS, NODE) = 9;
    at(il.target, 0, 4, 2) = 9;                       // the caller's root
    at(il.layout, 1, NUM_LAYOUTS, 0) = 9;
    at(il.display, 1, NUM_DISPLAYS, INDEX) = 9;
    at(il.target, 1, 4, 0) = 9;                       // node is a marker: not a valid target
    at(il.layout, 2, NUM_LAYOUTS, 0) = 9;             // the caller's decision wins over this one
    const std::vector<FunctionPlan> fp = decode_functions({mi, ii}, {ml, il});
    CHECK(fp.size() == 2 && fp[0].vars.size() == 2 && fp[1].vars.size() == 3);
    CHECK(fp[0].vars[1].display != Display::STRUCTURE && fp[0].vars[1].display != Display::NODE_MARKER);
    CHECK(fp[0].primary == 0);
    CHECK(fp[1].vars[0].display == Display::NODE_MARKER && fp[1].vars[0].target == 2);
    CHECK(fp[1].vars[2].layout == Layout::BINARY_TREE && fp[1].vars[2].display == Display::STRUCTURE);
    for (const FunctionPlan &f : fp)
      for (const VarPlan &v : f.vars)
        CHECK(v.target < 0 || f.vars[static_cast<size_t>(v.target)].display == Display::STRUCTURE);

    // recursive calls and later steps share the function's plan
    ExecutionTrace t;
    for (int depth = 2; depth <= 4; ++depth) {
      StepRecord s;
      s.function_name = "insert";
      s.variables = {{"node", prim("0x10", "Node *")}, {"key", prim("3")}, {"root", prim("0x10", "Node *")}};
      for (int i = 0; i < depth; ++i) {
        StackFrameInfo f;
        f.name = i + 1 < depth ? "insert" : "main";
        s.call_stack.push_back(f);
      }
      t.steps.push_back(s);
    }
    const std::vector<RenderPlan> sp = step_plans(t, fp);
    CHECK(sp.size() == 3);
    for (const RenderPlan &p : sp) {
      const VarPlan *node = p.find("node");
      CHECK(node && node->display == Display::NODE_MARKER && node->target >= 0);
      CHECK(p.vars[static_cast<size_t>(node->target)].name == "root");
    }
  }

  // ── Function inputs: adjacency lists and grids look different ────────────
  {
    auto inputs = [](RuntimeValue v) {
      ExecutionTrace t;
      StepRecord s;
      s.function_name = "f";
      s.variables = {{"x", std::move(v)}};
      t.steps = {s};
      const auto f = plan::function_inputs(t, std::vector<facts::StepFacts>(1));
      return f.empty() ? std::vector<int32_t>(plan::NUM_CAT, -1) : f[0].snap_cat;
    };
    RuntimeValue adj, grid;
    adj.kind = grid.kind = ValueKind::ARRAY;
    adj.elements = {array({1, 2}), array({0}), array({0})};
    grid.elements = {array({7, 8}), array({9, 7})};
    const auto a = inputs(adj), b = inputs(grid);
    CHECK(a[plan::CAT_INNER] == 3 && a[plan::CAT_RECT] == 1);   // symmetric indices, ragged
    CHECK(b[plan::CAT_INNER] == 1 && b[plan::CAT_RECT] == 2);   // not indices, rectangular
    CHECK((plan::run_snapshots(3) == std::vector<int>{0, 1, 2}));
    CHECK(plan::run_snapshots(60).size() == static_cast<size_t>(plan::RUN_SNAPSHOTS));
    CHECK(plan::run_snapshots(60).front() == 0 && plan::run_snapshots(60).back() == 59);
  }

  std::cout << "[Test] All render-plan tests passed!\n";
  return 0;
}
