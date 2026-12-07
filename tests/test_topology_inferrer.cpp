#include "runtime/topology_inferrer.h"
#include "common/trace_model.h"
#include <cassert>
#include <iostream>

int run_topology_inferrer_tests() {
  std::cout << "[Test] Running TopologyInferrer tests...\n";

  TopologyInferrer::init("model/onnx", "general", false);
  TopologyInferrer::set_language("python");
  TopologyInferrer::set_language("java");
  TopologyInferrer::set_language("go");
  TopologyInferrer::set_language("general");

  assert(TopologyInferrer::label_to_topology("BINARY_TREE") == DSATopology::BINARY_TREE);
  assert(TopologyInferrer::label_to_topology("LINKED_LIST") == DSATopology::LINKED_LIST);
  assert(TopologyInferrer::label_to_topology("GRID_2D") == DSATopology::GRID_2D);
  assert(TopologyInferrer::label_to_topology("STACK") == DSATopology::STACK);
  assert(TopologyInferrer::label_to_topology("QUEUE") == DSATopology::QUEUE);
  assert(TopologyInferrer::label_to_topology("SEQUENCE_1D") == DSATopology::SEQUENCE_1D);
  assert(TopologyInferrer::label_to_topology("GENERIC_SCALAR") == DSATopology::GENERIC_SCALAR);

  assert(TopologyInferrer::label_to_role("PRIMARY_ROOT") == VariableRole::PRIMARY_ROOT);
  assert(TopologyInferrer::label_to_role("INDEX_CURSOR") == VariableRole::INDEX_CURSOR);
  assert(TopologyInferrer::label_to_role("SCRATCH_OR_ACCUM") == VariableRole::SCRATCH_OR_ACCUM);

  // Synthetic StepRecord with a scalar and a 1D array
  ExecutionTrace trace;
  trace.source_file = "test_two_sum.py";
  StepRecord step;
  step.line = 3;
  step.variables = {
      {"nums", RuntimeValue{}},
      {"target", RuntimeValue{}},
  };
  trace.steps.push_back(step);

  StepAnalysisResult res = TopologyInferrer::analyze_step(step, trace);
  assert(res.variables.size() == 2);
  assert(!res.primary_var.empty());

  TopologyInferrer::shutdown();
  std::cout << "[Test] All TopologyInferrer tests passed!\n";
  return 0;
}
