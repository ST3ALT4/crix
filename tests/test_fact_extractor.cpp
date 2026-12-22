// Program facts (src/static/fact_extractor.cpp) on small sources in each
// language, with hand-built traces (no debugger needed).
#include "static/fact_extractor.h"

#include <iostream>

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::cerr << "  check failed: " #cond " (line " << __LINE__ << ")\n"; \
      return 1;                                                            \
    }                                                                      \
  } while (0)

namespace {

RuntimeValue val(const std::string &v, size_t len = 0) {
  RuntimeValue r;
  r.raw_value = v;
  r.elements.resize(len);
  return r;
}

// one step per line in [lo, hi] of `fn`, with the given variables
void add_steps(ExecutionTrace &t, const std::string &fn, int lo, int hi,
               const std::vector<std::pair<std::string, RuntimeValue>> &vars) {
  for (int l = lo; l <= hi; ++l) {
    StepRecord s;
    s.step_number = static_cast<int>(t.steps.size());
    s.function_name = fn;
    s.line = l;
    s.variables = vars;
    t.steps.push_back(s);
  }
}

bool has(const facts::ProgramFacts &pf, const std::string &fn, const std::string &v, uint32_t f) {
  auto it = pf.vars.find({fn, v});
  return it != pf.vars.end() && (it->second.flags & f) == f;
}

bool rel(const facts::ProgramFacts &pf, int r, const std::string &a, const std::string &b) {
  for (const auto &[rr, f, x, y] : pf.rels)
    if (rr == r && x == a && y == b) return true;
  return false;
}

int test_c() {
  const std::string src =
      "#include <stdio.h>\n"                             // 1
      "int sum(int *a, int n) {\n"                       // 2
      "    int s = 0;\n"                                 // 3
      "    for (int i = 0; i < n; i++) s += a[i];\n"     // 4
      "    return s;\n"                                  // 5
      "}\n"                                              // 6
      "struct Node { int v; struct Node *next; };\n"     // 7
      "int main(void) {\n"                               // 8
      "    int arr[4] = {1, 2, 3, 4};\n"                 // 9
      "    struct Node *cur = head;\n"                   // 10
      "    while (cur != NULL) cur = cur->next;\n"       // 11
      "    printf(\"%d\\n\", sum(arr, 4));\n"            // 12
      "}\n";
  ExecutionTrace t;
  t.source_file = "x.c";
  add_steps(t, "sum", 3, 5, {{"a", val("0x10", 4)}, {"n", val("4")}, {"s", val("0")}, {"i", val("0")}});
  add_steps(t, "main", 9, 12, {{"arr", val("", 4)}, {"cur", val("0x20")}, {"head", val("0x20")}});
  const auto pf = facts::extract_static(src, crix::SourceLanguage::C, t);
  CHECK(has(pf, "sum", "a", facts::SUBSCRIPTED | facts::PARAM));
  CHECK(has(pf, "sum", "i", facts::SUBSCRIPT | facts::INCREMENTED | facts::COMPARED | facts::LOOP_HEADER));
  CHECK(has(pf, "sum", "s", facts::ACCUMULATED | facts::RETURNED));
  CHECK(has(pf, "sum", "n", facts::PARAM | facts::COMPARED));
  CHECK(rel(pf, facts::INDEXES, "i", "a"));
  CHECK(rel(pf, facts::COMPARED_WITH, "i", "n"));
  CHECK(has(pf, "main", "cur", facts::FIELD_STEP));
  CHECK(rel(pf, facts::ASSIGNED_FROM, "cur", "head"));
  CHECK(has(pf, "main", "arr", facts::ARG_TO_FN));

  const auto sf = facts::compute_step_facts(pf, t);
  CHECK(sf.size() == t.steps.size());
  bool alias = false;  // cur and head share an address in main's steps
  for (const auto &r : sf.back().rels) alias |= r[0] == facts::ALIAS;
  CHECK(alias);
  CHECK(sf[0].vars[3].in_bounds == 1);  // i = 0 within a's 4 elements
  return 0;
}

int test_python() {
  const std::string src =
      "from collections import deque\n"        // 1
      "class Solution:\n"                      // 2
      "    def bfs(self, adj, start):\n"       // 3
      "        seen = [False] * len(adj)\n"    // 4
      "        q = deque([start])\n"           // 5
      "        total = 0\n"                    // 6
      "        while q:\n"                     // 7
      "            u = q.popleft()\n"          // 8
      "            total += u\n"               // 9
      "            for w in adj[u]:\n"         // 10
      "                if not seen[w]:\n"      // 11
      "                    q.append(w)\n"      // 12
      "        return total\n";                // 13
  ExecutionTrace t;
  t.source_file = "x.py";
  add_steps(t, "Solution", 2, 3, {});
  add_steps(t, "bfs", 4, 13,
            {{"self", val("<Solution object at 0x7f>")}, {"adj", val("", 3)}, {"start", val("0")},
             {"seen", val("", 3)}, {"q", val("", 1)}, {"total", val("0")}, {"u", val("0")}, {"w", val("1")}});
  const auto pf = facts::extract_static(src, crix::SourceLanguage::PYTHON, t);
  CHECK(has(pf, "bfs", "adj", facts::PARAM | facts::SUBSCRIPTED));
  CHECK(has(pf, "bfs", "q", facts::PUSHED | facts::POPPED_FRONT));
  CHECK(has(pf, "bfs", "total", facts::ACCUMULATED | facts::RETURNED));
  CHECK(has(pf, "bfs", "u", facts::SUBSCRIPT));
  CHECK(rel(pf, facts::INDEXES, "u", "adj"));
  CHECK(rel(pf, facts::INDEXES, "w", "seen"));
  CHECK(rel(pf, facts::ITERATES, "w", "adj"));
  CHECK(!has(pf, "bfs", "w", facts::SUBSCRIPTED));
  return 0;
}

int test_go() {
  const std::string src =
      "package main\n"                                  // 1
      "func search(a []int, x int) int {\n"             // 2
      "\tlo, hi := 0, len(a)-1\n"                       // 3
      "\tfor lo <= hi {\n"                              // 4
      "\t\tmid := (lo + hi) / 2\n"                      // 5
      "\t\tif a[mid] < x {\n"                           // 6
      "\t\t\tlo = mid + 1\n"                            // 7
      "\t\t} else {\n"                                  // 8
      "\t\t\thi = mid - 1\n"                            // 9
      "\t\t}\n"                                         // 10
      "\t}\n"                                           // 11
      "\treturn lo\n"                                   // 12
      "}\n"                                             // 13
      "func main() {\n"                                 // 14
      "\tst := []int{}\n"                               // 15
      "\tfor i := 0; i < 3; i++ {\n"                    // 16
      "\t\tst = append(st, i)\n"                        // 17
      "\t}\n"                                           // 18
      "\tst = st[:len(st)-1]\n"                         // 19
      "}\n";
  ExecutionTrace t;
  t.source_file = "x.go";
  add_steps(t, "main.search", 3, 12,
            {{"a", val("", 5)}, {"x", val("3")}, {"lo", val("0")}, {"hi", val("4")}, {"mid", val("2")}});
  add_steps(t, "main.main", 15, 19, {{"st", val("", 0)}, {"i", val("0")}});
  const auto pf = facts::extract_static(src, crix::SourceLanguage::GO, t);
  CHECK(has(pf, "search", "lo", facts::COMPARED | facts::LOOP_HEADER | facts::RETURNED));
  CHECK(rel(pf, facts::COMPARED_WITH, "lo", "hi"));
  CHECK(rel(pf, facts::INDEXES, "mid", "a"));
  CHECK(rel(pf, facts::ASSIGNED_FROM, "lo", "mid"));
  CHECK(has(pf, "search", "a", facts::PARAM));
  CHECK(has(pf, "main", "st", facts::PUSHED | facts::POPPED_BACK));
  CHECK(has(pf, "main", "i", facts::LOOP_HEADER | facts::INCREMENTED));
  return 0;
}

int test_rust() {
  const std::string src =
      "impl Solution {\n"                                                      // 1
      "    pub fn reverse(head: Option<Box<ListNode>>) -> Option<Box<ListNode>> {\n"  // 2
      "        let mut prev: Option<Box<ListNode>> = None;\n"                  // 3
      "        let mut cur = head;\n"                                          // 4
      "        while let Some(mut node) = cur {\n"                             // 5
      "            cur = node.next.take();\n"                                  // 6
      "            node.next = prev;\n"                                        // 7
      "            prev = Some(node);\n"                                       // 8
      "        }\n"                                                            // 9
      "        prev\n"                                                         // 10
      "    }\n"                                                                // 11
      "    fn bump(v: &mut Vec<i32>, i: usize, j: usize) { v.swap(i, j); }\n"  // 12
      "}\n";
  ExecutionTrace t;
  t.source_file = "x.rs";
  add_steps(t, "x::Solution::reverse", 3, 10,
            {{"head", val("0x1")}, {"prev", val("None")}, {"cur", val("0x1")}, {"node", val("0x1")}});
  add_steps(t, "x::Solution::bump", 12, 12, {{"v", val("", 3)}, {"i", val("0")}, {"j", val("1")}});
  const auto pf = facts::extract_static(src, crix::SourceLanguage::RUST, t);
  CHECK(has(pf, "reverse", "head", facts::PARAM));
  CHECK(has(pf, "reverse", "cur", facts::FIELD_STEP));
  CHECK(rel(pf, facts::FIELD_STEP_OF, "cur", "node"));
  CHECK(has(pf, "reverse", "node", facts::FIELD_WRITTEN));
  CHECK(rel(pf, facts::ASSIGNED_FROM, "prev", "node"));
  CHECK(!has(pf, "reverse", "prev", facts::ALLOCATES));  // Some(..) is not an allocation
  CHECK(rel(pf, facts::INDEXES, "i", "v"));
  CHECK(rel(pf, facts::INDEXES, "j", "v"));
  return 0;
}

}  // namespace

int run_fact_extractor_tests() {
  std::cout << "[Test] Running fact extractor tests...\n";
  if (test_c() || test_python() || test_go() || test_rust()) return 1;
  std::cout << "  fact extractor: all checks passed\n";
  return 0;
}
