#include "common/compiler_helper.h"
#include "common/trace_model.h"
#include <cassert>
#include <iostream>

int run_compiler_and_trace_tests() {
  std::cout << "[Test] Running CompilerHelper & TraceModel tests...\n";

  // DAP adapter detection
  assert(detect_dap_adapter("sol.py") == "debugpy");
  assert(detect_dap_adapter("sol.c") == "lldb-dap");
  assert(detect_dap_adapter("sol.cpp") == "lldb-dap");
  assert(detect_dap_adapter("sol.rs") == "lldb-dap");
  std::string go_adapter = detect_dap_adapter("sol.go");
  assert(go_adapter == "dlv-dap" || go_adapter == "lldb-dap");

  // Compilation failure on nonexistent file
  CompiledTarget bad = prepare_target("/tmp/nonexistent_crix_test_file_12345.cpp");
  assert(!bad.success);
  assert(!bad.error_message.empty());

  // TraceModel diagnostics & JSON serialization
  ExecutionTrace trace;
  trace.source_file = "lc_two_sum.py";
  trace.error_kind = TraceErrorKind::WRONG_ANSWER;
  trace.error_line = 5;
  trace.error_message = "Expected [0, 1] but got [1, 0]";
  trace.expected_output = "[0, 1]";
  trace.actual_output = "[1, 0]";
  trace.line_hits[3] = 1;
  trace.line_hits[4] = 4;

  StepRecord s;
  s.line = 3;
  trace.steps.push_back(s);

  std::string json = trace.to_json();
  assert(json.find("lc_two_sum.py") != std::string::npos);
  assert(trace.line_hits[4] == 4);

  // C array parameters show the caller's array, and what was written to it
  auto prim = [](const std::string &v) {
    RuntimeValue r;
    r.type_name = "int";
    r.raw_value = v;
    return r;
  };
  auto step = [&](const std::string &first, const std::string &second, const std::string &pointee) {
    RuntimeValue array, pointer;
    array.kind = ValueKind::ARRAY;
    array.type_name = "int[2]";
    array.elements = {prim(first), prim(second)};
    pointer.kind = ValueKind::STRUCT;
    pointer.type_name = "int *";
    pointer.fields = {{"*nums", prim(pointee)}};
    StepRecord r;
    r.call_stack.resize(2);
    r.call_stack[1].variables = {{"nums", array}};
    r.variables = {{"nums", pointer}};
    return r;
  };
  ExecutionTrace arrays;
  arrays.steps = {step("1", "2", "1"), step("1", "5", "1"), step("1", "5", "5")};
  prepare_for_display(arrays);
  assert(arrays.steps[0].variables[0].second.elements.size() == 2);
  assert(arrays.steps[1].delta.array_mutations.size() == 1);
  assert(arrays.steps[1].delta.array_mutations[0].index == 1);
  assert(arrays.steps[1].delta.array_mutations[0].prev_value == "2");
  assert(arrays.steps[1].delta.modified_vars.size() == 1);
  assert(arrays.steps[2].variables[0].second.kind == ValueKind::STRUCT);   // nums++: no longer the whole array

  // A Python deque is shown as a list
  RuntimeValue deque;
  deque.kind = ValueKind::STRUCT;
  deque.type_name = "deque";
  deque.fields = {{"maxlen", prim("None")}, {"0", prim("7")}, {"1", prim("8")}};
  ExecutionTrace queue;
  queue.steps.resize(1);
  queue.steps[0].variables = {{"q", deque}};
  prepare_for_display(queue);
  assert(queue.steps[0].variables[0].second.kind == ValueKind::ARRAY);
  assert(queue.steps[0].variables[0].second.elements.size() == 2);

  std::cout << "[Test] All CompilerHelper & TraceModel tests passed!\n";
  return 0;
}
