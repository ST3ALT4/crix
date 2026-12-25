// Program graph (src/static/program_graph.cpp): one real language-server session
// per installed server, over programs of model/data/real_programs/. A server that
// is not on PATH is skipped, not failed.
#include "check.h"
#include "common/subprocess.h"
#include "static/program_graph.h"

#include <iostream>
#include <string>

namespace {

std::string example(const std::string &name) {
  return std::string(CRIX_TEST_FIXTURE_DIR) + "/../../model/data/real_programs/" + name;
}

int find(const ProgramGraph &g, const std::string &name, const std::string &fn) {
  for (size_t i = 0; i < g.symbols.size(); ++i) {
    const auto &s = g.symbols[i];
    if (s.name == name && s.kind == 13 && s.function >= 0 && g.symbols[static_cast<size_t>(s.function)].name == fn)
      return static_cast<int>(i);
  }
  return -1;
}

// One live session: `var` declared in `fn` must be found.
int check_server(const std::string &server, const std::string &file, const std::string &var,
                 const std::string &fn) {
  if (!crix::program_exists(server)) {
    std::cout << "  skip " << file << ": " << server << " not on PATH\n";
    return 0;
  }
  ProgramGraphConfig cfg;
  cfg.verbose = true;
  const ProgramGraph g = build_program_graph(example(file), cfg);
  CHECK(!g.empty());
  CHECK(!g.source.empty());
  const int v = find(g, var, fn);
  if (v < 0) std::cerr << "  " << file << ": no " << fn << "::" << var << "\n";
  CHECK(v >= 0);
  const auto &s = g.symbols[static_cast<size_t>(v)];
  CHECK(s.kind == 13);
  std::cout << "  " << file << " (" << server << "): " << g.symbols.size() << " symbols\n";
  return 0;
}

} // namespace

int run_program_graph_tests() {
  if (check_server("clangd", "linked_list.cpp", "head", "main")) return 1;
  if (check_server("clangd", "quicksort.c", "pivot", "partition")) return 1;
  if (check_server("rust-analyzer", "hash_buckets.rs", "buckets", "main")) return 1;
  return 0;
}
