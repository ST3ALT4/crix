#include "common/doctor.h"

#include <iostream>
#include <string>
#include <vector>

int run_common_tests();
int run_harness_gen_tests();
int run_compiler_and_trace_tests();
int run_visual_scene_tests();
int run_fact_extractor_tests();
int run_program_graph_tests();
int run_plan_model_tests();
int run_tracing_tests();
int run_structure_graph_tests();
int run_server_tests();
int run_app_tests();
int run_answers_tests();
int run_check_tests();

struct Suite {
  const char *name;
  int (*fn)();
};

int main(int argc, char **argv) {
  crix::extend_path();
  std::string filter;
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    const std::string prefix = "--filter=";
    if (arg.rfind(prefix, 0) == 0) {
      filter = arg.substr(prefix.size());
    }
  }

  std::vector<Suite> suites = {
      {"common", run_common_tests},
      {"harness_gen", run_harness_gen_tests},
      {"compiler_and_trace", run_compiler_and_trace_tests},
      {"visual_scene", run_visual_scene_tests},
      {"fact_extractor", run_fact_extractor_tests},
      {"program_graph", run_program_graph_tests},
      {"plan_model", run_plan_model_tests},
      {"tracing", run_tracing_tests},
      {"structure_graph", run_structure_graph_tests},
      {"server", run_server_tests},
      {"app", run_app_tests},
      {"answers", run_answers_tests},
      {"check", run_check_tests},
  };

  int passed = 0;
  int failed = 0;

  for (const auto &s : suites) {
    if (!filter.empty() && std::string(s.name).find(filter) == std::string::npos) {
      continue;
    }
    std::cout << "\n=== Suite: " << s.name << " ===\n";
    int rc = s.fn();
    if (rc == 0) {
      std::cout << "[PASS] " << s.name << "\n";
      ++passed;
    } else {
      std::cout << "[FAIL] " << s.name << " (exit " << rc << ")\n";
      ++failed;
    }
  }

  std::cout << "\n========================================\n"
            << "crix-test summary: " << passed << " passed, " << failed << " failed\n"
            << "========================================\n";

  return failed == 0 ? 0 : 1;
}
