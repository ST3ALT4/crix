#include "common/compiler_helper.h"
#include "common/trace_model.h"
#include <cassert>
#include <iostream>

int run_compiler_and_trace_tests() {
  std::cout << "[Test] Running CompilerHelper & TraceModel tests...\n";

  // DAP adapter detection
  assert(detect_dap_adapter("sol.py") == "debugpy");
  assert(detect_dap_adapter("Main.java") == "java-debug");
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

  std::string json = trace.to_json(false);
  assert(json.find("lc_two_sum.py") != std::string::npos);
  assert(trace.line_hits[4] == 4);

  std::cout << "[Test] All CompilerHelper & TraceModel tests passed!\n";
  return 0;
}
