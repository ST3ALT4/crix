#include "visualizer/trace_visual_adapter.h"
#include "common/trace_model.h"
#include <cassert>
#include <iostream>
#include <string>

int run_visual_scene_tests() {
  std::cout << "[Test] Running visual scene tests...\n";

  // 1. Array writes: changed cells with their previous values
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

  RenderPlan arrPlan;
  arrPlan.vars = {{"arr", Layout::ARRAY, Display::STRUCTURE}};
  arrPlan.primary = 0;
  VisualScene arrScene = build_visual_scene(step, arrPlan);
  assert(!arrScene.is_empty);
  assert(arrScene.nodes.size() == 2);
  assert(arrScene.nodes[0].is_mutated && arrScene.nodes[0].prev_value == "5");
  assert(arrScene.nodes[1].is_mutated && arrScene.nodes[1].prev_value == "3");

  // 2. Binary-search window and cursor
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
  // The plan, not names, makes left/right a range and mid a cursor over arr; target is watched.
  RenderPlan bsPlan;
  bsPlan.vars = {{"arr", Layout::ARRAY, Display::STRUCTURE},
                 {"left", Layout::SCALAR, Display::RANGE_BOUND, 0},
                 {"right", Layout::SCALAR, Display::RANGE_BOUND, 0},
                 {"mid", Layout::SCALAR, Display::INDEX_MARKER, 0},
                 {"target", Layout::SCALAR, Display::WATCH}};
  bsPlan.primary = 0;
  VisualScene bsScene = build_visual_scene(cmpStep, bsPlan);
  assert(bsScene.graph.window_start == 0 && bsScene.graph.window_end == 3);
  assert(bsScene.graph.focus_index == 1);
  assert(bsScene.pointers.size() == 3);    // left@0, mid@1, right@3
  assert(bsScene.watches.size() == 1 && bsScene.watches[0].name == "target");
  // 3. Caller-frame scope continuity when entering a helper function
  StepRecord helperStep;
  helperStep.line = 4;
  helperStep.function_name = "swap_helper";
  RuntimeValue ptrA{ValueKind::POINTER, "int *", "0x1000", {}, {}};
  RuntimeValue tmpV{ValueKind::PRIMITIVE, "int", "7", {}, {}};
  StackFrameInfo topFr{"swap_helper", "test.c", 4, {{"a", ptrA}, {"tmp", tmpV}}};
  StackFrameInfo callerFr{"main", "test.c", 18, {{"data", bsArr}}};
  helperStep.variables = {{"a", ptrA}, {"tmp", tmpV}, {"data", bsArr}};   // the tracer merges caller locals
  helperStep.call_stack = {topFr, callerFr};
  RenderPlan helperPlan;
  helperPlan.vars = {{"a", Layout::SCALAR, Display::WATCH}, {"tmp", Layout::SCALAR, Display::WATCH},
                     {"data", Layout::ARRAY, Display::STRUCTURE}};
  helperPlan.primary = 2;
  VisualScene helperScene = build_visual_scene(helperStep, helperPlan);
  assert(!helperScene.is_empty);
  assert(helperScene.title == "data");
  assert(helperScene.watches.size() == 2);

  // 4. Several structures: the second is a companion;
  //    a heap is drawn as its implicit tree.
  StepRecord multiStep;
  multiStep.function_name = "f";
  multiStep.variables = {{"data", bsArr}, {"pq", bsArr}};
  RenderPlan multiPlan;
  multiPlan.vars = {{"data", Layout::ARRAY, Display::STRUCTURE, -1, 2.0f},
                    {"pq", Layout::HEAP, Display::STRUCTURE, -1, 1.0f}};
  multiPlan.primary = 0;
  VisualScene multi = build_visual_scene(multiStep, multiPlan);
  assert(multi.title == "data" && multi.companions.size() == 1);
  assert(multi.companions[0].graph.layout == Layout::HEAP);
  assert(multi.companions[0].graph.edges.size() == 3);   // 0->1, 0->2, 1->3

  // 5. An empty structure stays empty: watched values are not its cells.
  RuntimeValue emptyArr;
  emptyArr.kind = ValueKind::ARRAY;
  StepRecord emptyStep;
  emptyStep.variables = {{"stack", emptyArr}, {"total", tgtV}};
  RenderPlan emptyPlan;
  emptyPlan.vars = {{"stack", Layout::STACK, Display::STRUCTURE}, {"total", Layout::SCALAR, Display::WATCH}};
  emptyPlan.primary = 0;
  VisualScene emptyScene = build_visual_scene(emptyStep, emptyPlan);
  assert(emptyScene.title == "stack" && emptyScene.nodes.empty());
  assert(emptyScene.watches.size() == 1 && emptyScene.watches[0].name == "total");
  std::cout << "[Test] All visual scene tests passed!\n";
  return 0;
}
