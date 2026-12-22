#include "visualizer/anim_engine.h"
#include "visualizer/trace_visual_adapter.h"
#include "common/trace_model.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>
#include <string>

static bool nearF(float a, float b, float eps = 1e-3f) {
  return std::abs(a - b) <= eps;
}

static VisualScene makeLinkedListScene(int nodeCount) {
  VisualScene s;
  s.title = "head";
  s.type_name = "Node *";
  s.is_empty = false;
  s.graph.layout = Layout::LINKED_LIST;
  for (int i = 1; i <= nodeCount; ++i) {
    StructureNode tn;
    tn.id = "n" + std::to_string(i);
    tn.label = std::to_string(i * 10);
    tn.type = "Node";
    s.graph.nodes.push_back(tn);

    VisualNode vn;
    vn.id = i;
    vn.label = tn.label;
    vn.kind = VisualNodeKind::POINTER_LINK;
    s.nodes.push_back(vn);

    if (i > 1) {
      StructureEdge te;
      te.from_id = "n" + std::to_string(i - 1);
      te.to_id = tn.id;
      te.label = "next";
      s.graph.edges.push_back(te);
    }
  }
  return s;
}

int run_anim_engine_tests() {
  std::cout << "[Test] Running AnimationEngine tests...\n";

  // 1. Easing curve invariants
  assert(nearF(AnimationEngine::easeSmooth(-0.5f), 0.0f));
  assert(nearF(AnimationEngine::easeSmooth(0.0f), 0.0f));
  assert(nearF(AnimationEngine::easeSmooth(0.5f), 0.5f));
  assert(nearF(AnimationEngine::easeSmooth(1.0f), 1.0f));
  assert(nearF(AnimationEngine::easeSmooth(1.5f), 1.0f));

  // 2. Forward & backward linked-list transitions + edge/text lockstep
  AnimationEngine engine;
  VisualScene s2 = makeLinkedListScene(2);
  VisualScene s3 = makeLinkedListScene(3);

  BuiltLayout l1 = engine.buildLayout(s2, DensityMode::COMFORTABLE, "", "", true);
  // 2 list nodes + 1 NULL terminator node = 3 nodes; 1 next edge + 2 dividers + 1 ->NULL edge = 4 edges
  assert(l1.nodes.size() == 3);
  assert(l1.animatedEdges.size() == 4);
  bool foundNullText = false;
  for (const auto &t : l1.texts) {
    if (t.text == "NULL") foundNullText = true;
  }
  assert(foundNullText);
  float n1PosStep2Nodes = l1.nodes[0].currPos[0];

  BuiltLayout l2 = engine.buildLayout(s3, DensityMode::COMFORTABLE, "", "", true);
  assert(l2.nodes.size() == 4);
  assert(l2.animatedEdges.size() == 6);
  // Existing node n1 shifted left when 3rd node was added; prevPos must match Step 1
  assert(nearF(l2.nodes[0].prevPos[0], n1PosStep2Nodes));
  assert(!nearF(l2.nodes[0].currPos[0], n1PosStep2Nodes));
  // New node n3 scales in from 0.55 * currSize
  assert(nearF(l2.nodes[2].prevSize[0], l2.nodes[2].currSize[0] * 0.55f));
  assert(nearF(l2.nodes[2].prevSize[1], l2.nodes[2].currSize[1] * 0.55f));

  // Text overlay for node n1 ("10") moves in lockstep with n1's prevPos -> currPos
  bool foundN1Text = false;
  for (const auto &t : l2.texts) {
    if (t.text == "10") {
      foundN1Text = true;
      assert(nearF(t.worldX - t.prevWorldX, l2.nodes[0].currPos[0] - l2.nodes[0].prevPos[0]));
      assert(t.worldX < l2.nodes[0].currPos[0]); // in left [data | next] compartment
    }
  }
  assert(foundN1Text);

  // New edge n2->n3 grows from p0 at progress=0 and reaches currP1 at progress=1
  bool foundNewN2N3 = false;
  for (size_t ei = 0; ei < l2.animatedEdges.size(); ++ei) {
    if (l2.animatedEdges[ei].key == "edge:n2->n3:next") {
      foundNewN2N3 = true;
      assert(l2.animatedEdges[ei].isNew);
      auto edgesT0 = AnimationEngine::evaluateEdges(l2, 0.0f);
      auto edgesT1 = AnimationEngine::evaluateEdges(l2, 1.0f);
      assert(nearF(edgesT0[ei].p1[0], l2.animatedEdges[ei].currP0[0]));
      assert(nearF(edgesT0[ei].color[3], 0.0f));
      assert(nearF(edgesT1[ei].p1[0], l2.animatedEdges[ei].currP1[0]));
      assert(edgesT1[ei].color[3] > 0.9f);
    }
  }
  assert(foundNewN2N3);

  // Stepping backward (s3 -> s2) must animate from s3's positions back to s2's
  BuiltLayout lBack = engine.buildLayout(s2, DensityMode::COMFORTABLE, "", "", true);
  assert(lBack.nodes.size() == 3);
  assert(nearF(lBack.nodes[0].prevPos[0], l2.nodes[0].currPos[0]));
  assert(nearF(lBack.nodes[0].currPos[0], n1PosStep2Nodes));

  // resetTransitions() clears previous state
  engine.resetTransitions();
  BuiltLayout lReset = engine.buildLayout(s3, DensityMode::COMFORTABLE, "", "", false);
  assert(nearF(lReset.nodes[0].prevPos[0], lReset.nodes[0].currPos[0]));

  // 3. Array swap detection, prev_value, and narration
  ExecutionTrace trace;
  StepRecord step;
  step.line = 12;
  step.function_name = "bubble_sort";
  RuntimeValue arrVal;
  arrVal.kind = ValueKind::ARRAY;
  arrVal.type_name = "int[2]";
  for (int v : {3, 5}) {
    RuntimeValue elem;
    elem.kind = ValueKind::PRIMITIVE;
    elem.type_name = "int";
    elem.raw_value = std::to_string(v);
    arrVal.elements.push_back(elem);
  }
  step.variables.push_back({"arr", arrVal});
  step.delta.modified_vars = {"arr"};
  step.delta.array_mutations = {
      {"arr", 0, "5", "3"},
      {"arr", 1, "3", "5"},
  };
  trace.steps.push_back(step);

  RenderPlan arrPlan;
  arrPlan.vars = {{"arr", Layout::ARRAY, Display::STRUCTURE}};
  arrPlan.primary = 0;
  VisualScene arrScene = TraceVisualAdapter::buildVisualScene(step, arrPlan);
  assert(!arrScene.is_empty);
  assert(arrScene.nodes.size() == 2);
  assert(arrScene.nodes[0].is_mutated && arrScene.nodes[0].prev_value == "5");
  assert(arrScene.nodes[1].is_mutated && arrScene.nodes[1].prev_value == "3");
  assert(arrScene.narration.find("Swap") != std::string::npos);

  engine.resetTransitions();
  BuiltLayout arrLayout = engine.buildLayout(arrScene, DensityMode::COMFORTABLE, "", "", true);
  bool foundSwapText = false;
  bool foundWas5Text = false;
  for (const auto &t : arrLayout.texts) {
    if (t.text == "swap") foundSwapText = true;
    if (t.text == "was 5") foundWas5Text = true;
  }
  assert(foundSwapText);
  assert(foundWas5Text);

  // 4. Explicit comparison summary & binary-search active window
  StepRecord cmpStep;
  cmpStep.line = 15;
  cmpStep.function_name = "binary_search";
  RuntimeValue bsArr;
  bsArr.kind = ValueKind::ARRAY;
  bsArr.type_name = "int[4]";
  for (int v : {1, 3, 7, 9}) {
    RuntimeValue el;
    el.kind = ValueKind::PRIMITIVE;
    el.type_name = "int";
    el.raw_value = std::to_string(v);
    bsArr.elements.push_back(el);
  }
  RuntimeValue leftV{ValueKind::PRIMITIVE, "int", "0", {}, {}};
  RuntimeValue rightV{ValueKind::PRIMITIVE, "int", "3", {}, {}};
  RuntimeValue midV{ValueKind::PRIMITIVE, "int", "1", {}, {}};
  RuntimeValue tgtV{ValueKind::PRIMITIVE, "int", "9", {}, {}};
  cmpStep.variables = {{"arr", bsArr}, {"left", leftV}, {"right", rightV}, {"mid", midV}, {"target", tgtV}};
  ExecutionTrace bsTrace;
  bsTrace.steps.push_back(cmpStep);
  // The plan, not names, makes left/right a range and mid a cursor over arr; target is watched.
  RenderPlan bsPlan;
  bsPlan.vars = {{"arr", Layout::ARRAY, Display::STRUCTURE},
                 {"left", Layout::SCALAR, Display::RANGE_BOUND, 0},
                 {"right", Layout::SCALAR, Display::RANGE_BOUND, 0},
                 {"mid", Layout::SCALAR, Display::INDEX_MARKER, 0},
                 {"target", Layout::SCALAR, Display::WATCH}};
  bsPlan.primary = 0;
  VisualScene bsScene = TraceVisualAdapter::buildVisualScene(cmpStep, bsPlan);
  assert(bsScene.graph.window_start == 0 && bsScene.graph.window_end == 3);
  assert(bsScene.graph.focus_index == 1);
  assert(bsScene.pointers.size() == 3);    // left@0, mid@1, right@3
  assert(bsScene.watches.size() == 1 && bsScene.watches[0].name == "target");
  // Re-evaluate layout for hollow window frame (shapeKind == 4.0f)
  engine.resetTransitions();
  BuiltLayout bsLayout = engine.buildLayout(bsScene, DensityMode::COMFORTABLE, "", "", false);
  bool foundHollowWin = false;
  for (const auto &nd : bsLayout.nodes) {
    if (nd.shapeKind > 3.5f) foundHollowWin = true;
  }
  assert(foundHollowWin);

  // 5. Circular tree nodes & non-overlapping subtree layout
  VisualScene treeScene;
  treeScene.title = "root";
  treeScene.is_empty = false;
  treeScene.graph.layout = Layout::BINARY_TREE;
  for (int i = 1; i <= 5; ++i) {
    StructureNode tn;
    tn.id = "t" + std::to_string(i);
    tn.label = std::to_string(i * 10);
    treeScene.graph.nodes.push_back(tn);
    VisualNode vn;
    vn.id = i;
    vn.label = tn.label;
    treeScene.nodes.push_back(vn);
  }
  treeScene.graph.edges = {
      {"t1", "t2", "left", false},
      {"t1", "t3", "right", false},
      {"t2", "t4", "left", false},
      {"t2", "t5", "right", false},
  };
  engine.resetTransitions();
  BuiltLayout treeLayout = engine.buildLayout(treeScene, DensityMode::COMFORTABLE, "", "", false);
  assert(treeLayout.nodes.size() == 5);
  for (const auto &nd : treeLayout.nodes) {
    assert(nearF(nd.shapeKind, 3.0f));
  }
  // Siblings t4 and t5 must not overlap horizontally
  assert(std::abs(treeLayout.nodes[3].currPos[0] - treeLayout.nodes[4].currPos[0]) >= 50.0f);

  // 6. Caller-frame scope continuity when entering a helper function
  StepRecord helperStep;
  helperStep.line = 4;
  helperStep.function_name = "swap_helper";
  RuntimeValue ptrA{ValueKind::POINTER, "int *", "0x1000", {}, {}};
  RuntimeValue tmpV{ValueKind::PRIMITIVE, "int", "7", {}, {}};
  StackFrameInfo topFr{1, "swap_helper", "test.c", 4, 1, {{"a", ptrA}, {"tmp", tmpV}}};
  StackFrameInfo callerFr{2, "main", "test.c", 18, 1, {{"data", bsArr}}};
  helperStep.variables = {{"a", ptrA}, {"tmp", tmpV}, {"data", bsArr}};   // the tracer merges caller locals
  helperStep.call_stack = {topFr, callerFr};
  RenderPlan helperPlan;
  helperPlan.vars = {{"a", Layout::SCALAR, Display::WATCH}, {"tmp", Layout::SCALAR, Display::WATCH},
                     {"data", Layout::ARRAY, Display::STRUCTURE}};
  helperPlan.primary = 2;
  VisualScene helperScene = TraceVisualAdapter::buildVisualScene(helperStep, helperPlan);
  assert(!helperScene.is_empty);
  assert(helperScene.title == "data");
  assert(helperScene.scope_source == "from main()");
  assert(helperScene.watches.size() == 2);

  // 7. Several structures: the second is a companion laid out below with prefixed keys;
  //    a heap is drawn as its implicit tree.
  StepRecord multiStep;
  multiStep.function_name = "f";
  multiStep.variables = {{"data", bsArr}, {"pq", bsArr}};
  RenderPlan multiPlan;
  multiPlan.vars = {{"data", Layout::ARRAY, Display::STRUCTURE, -1, 2.0f},
                    {"pq", Layout::HEAP, Display::STRUCTURE, -1, 1.0f}};
  multiPlan.primary = 0;
  VisualScene multi = TraceVisualAdapter::buildVisualScene(multiStep, multiPlan);
  assert(multi.title == "data" && multi.companions.size() == 1);
  assert(multi.companions[0].graph.layout == Layout::HEAP);
  assert(multi.companions[0].graph.edges.size() == 3);   // 0->1, 0->2, 1->3
  engine.resetTransitions();
  BuiltLayout multiLayout = engine.buildLayout(multi, DensityMode::COMFORTABLE, "", "", false);
  float mainMaxY = -1e9f, compMinY = 1e9f;
  for (const auto &hb : multiLayout.hitboxes) {
    if (hb.key.rfind("s1:", 0) == 0) compMinY = std::min(compMinY, hb.minY);
    else mainMaxY = std::max(mainMaxY, hb.maxY);
  }
  assert(compMinY < 1e9f && compMinY > mainMaxY);   // companion below, no overlap

  std::cout << "[Test] All AnimationEngine tests passed!\n";
  return 0;
}
