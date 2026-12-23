// Traces real programs through the debug adapters: values the tracer has to
// read carefully or rebuild. Cases whose tools are not installed are skipped.
#include "common/compiler_helper.h"
#include "common/value_utils.h"
#include "model/plan_model.h"
#include "runtime/runtime_analyze.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::cerr << "  check failed: " #cond " (line " << __LINE__ << ")\n"; \
      return 1;                                                            \
    }                                                                      \
  } while (0)

#ifndef CRIX_TEST_FIXTURE_DIR
#define CRIX_TEST_FIXTURE_DIR "tests/fixtures"
#endif

namespace {

bool installed(const std::string &tool) {
  return std::system(("command -v " + tool + " >/dev/null 2>&1").c_str()) == 0;
}

RuntimeResult trace(const std::string &src) {
  CompiledTarget target = prepare_target(src);
  RuntimeResult r;
  if (!target.success) {
    r.error_message = target.error_message;
    return r;
  }
  const ProgramGraph graph = compute_plan_inputs(ExecutionTrace{}, src).graph;
  RuntimeConfig cfg;
  cfg.adapter_path = detect_dap_adapter(src);
  cfg.max_steps = 200;
  cfg.graph = &graph;
  return runtime_analyze_dap(target.binary_path, src, cfg);
}

// The variable's last value in `fn`, nullptr if never shown there.
const RuntimeValue *last(const ExecutionTrace &t, const std::string &fn, const std::string &name) {
  const RuntimeValue *out = nullptr;
  for (const auto &s : t.steps)
    if (s.function_name.find(fn) != std::string::npos)
      for (const auto &v : s.variables)
        if (v.first == name) out = &v.second;
  return out;
}

const RuntimeValue *field(const RuntimeValue *v, const std::string &name) {
  if (v)
    for (const auto &f : v->fields)
      if (f.first == name) return &f.second;
  return nullptr;
}

}  // namespace

int run_tracing_tests() {
  const std::string dir = CRIX_TEST_FIXTURE_DIR;
  if (!installed("lldb-dap") || !installed("clangd")) {
    std::cout << "  skipped: lldb-dap or clangd is not installed\n";
    return 0;
  }

  // Variable-length arrays: lldb must not size them before they are declared.
  {
    const RuntimeResult r = trace(dir + "/vla.cpp");
    if (!r.success) std::cerr << "  " << r.error_message << "\n";
    CHECK(r.success);
    for (const auto &s : r.trace.steps)
      for (const auto &v : s.variables)
        if (v.first == "f" && s.function_name.find("table") != std::string::npos) CHECK(s.line > 11);
    const RuntimeValue *f = last(r.trace, "table", "f");
    CHECK(f && f->elements.size() == 4 && f->elements[1].raw_value == "7");
    const RuntimeValue *pre = last(r.trace, "table", "pre");
    CHECK(pre && pre->elements.size() == 5 && pre->elements[4].elements.size() == 4);
    CHECK(pre->elements[2].elements[3].raw_value == "9" && pre->elements[2].elements[2].raw_value == "0");
  }

  // Python: debugpy is found from any folder, as editors start crix elsewhere.
  if (std::filesystem::exists(crix::exe_dir() + "/../.venv/bin/python")) {
    const auto before = std::filesystem::current_path();
    std::filesystem::current_path("/");
    const RuntimeResult r = trace(dir + "/count.py");
    std::filesystem::current_path(before);
    if (!r.success) std::cerr << "  " << r.error_message << "\n";
    CHECK(r.success);
    const RuntimeValue *total = last(r.trace, "count", "total");
    CHECK(total && total->raw_value == "3");
  } else {
    std::cout << "  skipped Python: no .venv next to the build\n";
  }

  // Rust: containers have elements, smart pointers are node pointers.
  if (!installed("rustc") || !installed("rust-analyzer")) {
    std::cout << "  skipped Rust: rustc or rust-analyzer is not installed\n";
    return 0;
  }
  {
    const RuntimeResult r = trace(dir + "/nodes.rs");
    if (!r.success) std::cerr << "  " << r.error_message << "\n";
    CHECK(r.success);
    const RuntimeValue *rows = last(r.trace, "main", "rows");
    CHECK(rows && rows->elements.size() == 2 && rows->elements[0].elements.size() == 2);
    const RuntimeValue *head = last(r.trace, "main", "head");
    const RuntimeValue *next = field(head, "next");
    CHECK(head && head->raw_value.rfind("0x", 0) == 0 && head->type_name.find("ListNode *") != std::string::npos);
    CHECK(next && field(next, "val") && field(next, "val")->raw_value == "2");
    CHECK(field(next, "next") && field(next, "next")->raw_value == "0x0");
    const RuntimeValue *left = field(last(r.trace, "main", "root"), "left");
    const RuntimeValue *handle = last(r.trace, "main", "left");
    CHECK(left && field(left, "val") && field(left, "val")->raw_value == "3");
    CHECK(handle && handle->raw_value == left->raw_value);   // the same node, by address
  }
  return 0;
}
