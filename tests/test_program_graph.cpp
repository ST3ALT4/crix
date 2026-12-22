// Program graph (src/static/program_graph.cpp): resolve() on a hand-built
// graph, and one real language-server session per installed server over the
// model/data/real_programs/. A server that is not on PATH is skipped, not failed.
#include "static/program_graph.h"
#include "common/trace_model.h"

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::cerr << "  check failed: " #cond " (line " << __LINE__ << ")\n"; \
      return 1;                                                            \
    }                                                                      \
  } while (0)

namespace {

bool on_path(const std::string &exe) {
  const char *path = std::getenv("PATH");
  std::stringstream ss(path ? path : "");
  for (std::string dir; std::getline(ss, dir, ':');) {
    if (!dir.empty() && access((dir + "/" + exe).c_str(), X_OK) == 0) return true;
  }
  return false;
}

std::string example(const std::string &name) {
  return std::string(CRIX_TEST_FIXTURE_DIR) + "/../../model/data/real_programs/" + name;
}

int find(const ProgramGraph &g, const std::string &name, const std::string &fn) {
  for (size_t i = 0; i < g.symbols.size(); ++i) {
    const auto &s = g.symbols[i];
    if (s.name == name && s.function >= 0 && g.symbols[static_cast<size_t>(s.function)].name == fn)
      return static_cast<int>(i);
  }
  return -1;
}

int occurrences_of(const ProgramGraph &g, int sym) {
  int n = 0;
  for (const auto &o : g.occurrences) n += o.sym == sym;
  return n;
}

int test_resolve() {
  ProgramGraph g;
  auto add = [&](const std::string &name, int kind, int line, int fn, int full_end = -1) {
    ProgramGraph::Symbol s;
    s.name = name;
    s.kind = kind;
    s.def_line = line;
    s.def_col = 4;
    s.full_start = line;
    s.full_end = full_end;
    s.function = fn;
    g.symbols.push_back(s);
    return static_cast<int>(g.symbols.size()) - 1;
  };
  const int count = add("count", 13, 0, -1);           // global
  const int f = add("solve", 12, 2, -1, 20);
  const int i1 = add("i", 13, 4, f);                    // for (int i ...) at line 5
  const int i2 = add("i", 13, 10, f);                   // shadowing i at line 11
  const int m = add("main", 12, 22, -1, 30);
  const int im = add("i", 13, 23, m);

  CHECK(g.resolve("solve", "i", 6) == i1);
  CHECK(g.resolve("solve", "i", 12) == i2);
  CHECK(g.resolve("solve(int*, int)", "i @ a.c:11", 12) == i2);   // lldb qualified / shadowed names
  CHECK(g.resolve("Solution::solve", "i", 6) == i1);
  CHECK(g.resolve("main.main", "i", 24) == im);                    // Go-style qualified function
  CHECK(g.resolve("solve", "i", 3) == i1);                         // before any declaration: earliest
  CHECK(g.resolve("solve", "count", 6) == count);                  // global fallback
  CHECK(g.resolve("solve", "missing", 6) == -1);
  CHECK(g.resolve("solve", "solve", 6) == -1);                     // functions are not variables
  CHECK(g.resolve("solve", "count", 6) == count);

  // Steps: the debugger merges the caller frame's locals into the step.
  const int sol = add("sol", 13, 24, m);
  const int cnt_main = add("count", 13, 25, m);                    // shadows the global in main
  StepRecord st;
  st.function_name = "Solution::solve(int)::Node::Node(int)";     // nested ctor: not a graph function
  st.line = 6;
  StackFrameInfo f0, f1, f2;
  f0.name = st.function_name; f0.line = 6;
  f1.name = "Solution::solve(int)"; f1.line = 6;
  f2.name = "main"; f2.line = 26;
  st.call_stack = {f0, f1, f2};
  CHECK(g.resolve(st, "i") == i1);              // from the caller solve()
  CHECK(g.resolve(st, "sol") == sol);           // from main, two frames up
  CHECK(g.resolve(st, "count") == cnt_main);    // a caller's local beats the global
  CHECK(g.resolve(st, "this") == -1);
  return 0;
}

// One live session: `var` declared in `fn` must be found, highlighted at least
// `min_occ` times, resolvable from a trace line, and have hover text.
int check_server(const std::string &server, const std::string &file, const std::string &var,
                 const std::string &fn, int min_occ) {
  if (!on_path(server)) {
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
  CHECK(occurrences_of(g, v) >= min_occ);
  CHECK(!s.hover.empty());
  CHECK(g.resolve(fn, var, s.def_line + 2) == v);
  bool def_occ = false;
  for (const auto &o : g.occurrences) {
    CHECK(o.sym >= 0 && o.sym < static_cast<int>(g.symbols.size()));
    CHECK(o.start < o.end);
    // every occurrence spans its symbol's name (byte columns)
    const std::string &name = g.symbols[static_cast<size_t>(o.sym)].name;
    std::stringstream ss(g.source);
    std::string line;
    for (int l = 0; l <= o.line; ++l) std::getline(ss, line);
    if (line.substr(static_cast<size_t>(o.start), static_cast<size_t>(o.end - o.start)) != name) {
      std::cerr << "  " << file << ":" << o.line + 1 << ":" << o.start << " is not '" << name << "'\n";
      return 1;
    }
    def_occ |= o.sym == v && o.is_def;
  }
  CHECK(def_occ);
  std::cout << "  " << file << " (" << server << "): " << g.symbols.size() << " symbols, " << g.occurrences.size()
            << " occurrences, " << var << " hover \"" << s.hover.substr(0, s.hover.find('\n')) << "\"\n";
  return 0;
}

} // namespace

int run_program_graph_tests() {
  if (test_resolve()) return 1;
  if (check_server("clangd", "linked_list.cpp", "head", "main", 5)) return 1;
  if (check_server("clangd", "quicksort.c", "pivot", "partition", 2)) return 1;
  if (check_server("gopls", "bst.go", "cur", "main", 3)) return 1;
  if (check_server("pyright-langserver", "graph_bfs.py", "visited", "bfs", 3)) return 1;
  if (check_server("pyright-langserver", "graph_bfs.py", "adj", "bfs", 2)) return 1;      // parameter
  if (check_server("pyright-langserver", "graph_bfs.py", "start", "bfs", 2)) return 1;    // parameter
  if (on_path("pyright-langserver")) {   // parameters are flagged even when documentSymbol lists them
    const ProgramGraph g = build_program_graph(example("graph_bfs.py"));
    const int adj = find(g, "adj", "bfs"), visited = find(g, "visited", "bfs");
    CHECK(adj >= 0 && g.symbols[static_cast<size_t>(adj)].param);
    CHECK(visited >= 0 && !g.symbols[static_cast<size_t>(visited)].param);
  }
  {   // `self.val = val`: the parameter, not the attribute, is the variable `val` in __init__
    std::string tmpl = "/tmp/crix-graph-test-XXXXXX";
    if (on_path("pyright-langserver") && mkdtemp(tmpl.data())) {
      const std::string py = tmpl + "/node.py";
      FILE *f = fopen(py.c_str(), "w");
      fputs("class Node:\n    def __init__(self, val):\n        self.val = val\n        self.next = None\n\n"
            "n = Node(3)\nprint(n.val)\n", f);
      fclose(f);
      const ProgramGraph g = build_program_graph(py);
      const int v = g.resolve("__init__", "val", 4);
      CHECK(v >= 0 && g.symbols[static_cast<size_t>(v)].param);
      for (const auto &s : g.symbols)
        if (s.def_line == 2 && s.name == "val") CHECK(s.kind == 8);
      remove(py.c_str());
      rmdir(tmpl.c_str());
    }
  }
  if (check_server("rust-analyzer", "hash_buckets.rs", "buckets", "main", 3)) return 1;
  return 0;
}
