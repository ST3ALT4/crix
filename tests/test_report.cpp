// The headless summary (src/report) and the growth guess in it.
#include "check.h"
#include "report/report.h"
#include "runtime/complexity_estimator.h"

#include <json/json.h>

#include <cstdio>
#include <functional>
#include <memory>
#include <unistd.h>

namespace {

RuntimeValue prim(const std::string &v, const std::string &type = "int") {
  RuntimeValue r;
  r.type_name = type;
  r.raw_value = v;
  return r;
}

RuntimeValue array(size_t n, const std::string &value = "0") {
  RuntimeValue r;
  r.kind = ValueKind::ARRAY;
  r.type_name = "int[]";
  r.elements.assign(n, prim(value));
  return r;
}

using Vars = std::vector<std::pair<std::string, RuntimeValue>>;

ExecutionTrace trace(const std::vector<Vars> &steps, const std::string &fn = "f", size_t depth = 1) {
  ExecutionTrace t;
  for (const Vars &v : steps) {
    StepRecord s;
    s.function_name = fn;
    s.variables = v;
    s.call_stack.resize(depth);
    for (auto &f : s.call_stack) f.name = fn;
    s.call_stack.resize(depth + 2);   // the harness below
    t.steps.push_back(s);
  }
  return t;
}

int test_growth() {
  auto o = [](const ExecutionTrace &t, const std::string &primary = "") { return estimate_complexity(t, primary).big_o; };
  CHECK(o(ExecutionTrace()) == "O(1)");
  CHECK(o(trace({{}})) == "O(1)");
  CHECK(o(trace({{{"n", prim("5")}}})) == "O(1)");
  CHECK(o(trace({{{"nums", array(5)}}})) == "O(n)");
  CHECK(o(trace({{{"nums", array(1)}}})) == "O(1)" && o(trace({{{"nums", array(0)}}}), "nums") == "O(1)");   // too small to tell

  const Vars window = {{"nums", array(8)}, {"Lo", prim("0")}, {"HI", prim("7")}, {"mid", prim("3")}};
  CHECK(o(trace({window, window})) == "O(log n)");
  CHECK(o(trace({window})) != "O(log n)");   // one look at the middle is no search

  std::vector<Vars> pairs;
  for (const char *j : {"1", "2", "1", "2", "1"}) pairs.push_back({{"nums", array(4)}, {"j", prim(j)}});
  CHECK(o(trace(pairs)) == "O(n²)");
  pairs = {{{"j", prim("'x'")}}, {{"j", prim("99999999999999999999")}}, {{"j", prim("")}}};   // not a number: ignored
  CHECK(o(trace(pairs)) == "O(1)");

  CHECK(o(trace({{{"n", prim("3")}}}, "fact", 3)) == "O(n)");
  CHECK(o(trace({{{"n", prim("3")}}}, "partition", 3)) == "O(n log n)");
  CHECK(o(trace({{{"n", prim("3")}}}, "partition", 1)) == "O(1)");   // called, but not recursive

  RuntimeValue grid = array(2);
  grid.elements = {array(3), array(3)};
  CHECK(o(trace({{{"g", grid}}}), "g") == "O(m·n)");

  // A string counts by its text; quotes that do not close must not harm.
  CHECK(o(trace({{{"s", prim("\"abc\"", "str")}}}), "s") == "O(n)");
  for (const char *odd : {"\"", "\"\"", "'", "", "0x10 \"ab"}) CHECK(!o(trace({{{"s", prim(odd, "str")}}}), "s").empty());

  RuntimeValue p = prim("0x10");
  p.kind = ValueKind::POINTER;
  RuntimeValue null = prim("0x0");
  null.kind = ValueKind::POINTER;
  CHECK(o(trace({{{"cur", p}}})) == "O(n)" && o(trace({{{"cur", null}}})) == "O(1)");
  return 0;
}

// What a function prints on stdout.
std::string printed(const std::function<void()> &f) {
  std::fflush(stdout);
  FILE *tmp = std::tmpfile();
  const int saved = dup(STDOUT_FILENO);
  dup2(fileno(tmp), STDOUT_FILENO);
  f();
  std::fflush(stdout);
  dup2(saved, STDOUT_FILENO);
  close(saved);
  std::rewind(tmp);
  std::string out;
  for (int c; (c = std::fgetc(tmp)) != EOF;) out += static_cast<char>(c);
  std::fclose(tmp);
  return out;
}

bool valid_utf8(const std::string &s) {
  for (size_t i = 0; i < s.size();) {
    const auto c = static_cast<unsigned char>(s[i]);
    const size_t n = c < 0x80 ? 1 : c >> 5 == 6 ? 2 : c >> 4 == 14 ? 3 : c >> 3 == 30 ? 4 : 0;
    if (!n || i + n > s.size()) return false;
    for (size_t k = 1; k < n; ++k)
      if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
    i += n;
  }
  return true;
}

int test_summary() {
  auto json = [](const ExecutionTrace &t, const std::vector<RenderPlan> &plans, Json::Value &out) {
    const std::string text = printed([&] { report_summary_json(t, plans, "dir/\"a\".py"); });
    std::unique_ptr<Json::CharReader> r(Json::CharReaderBuilder().newCharReader());
    std::string err;
    return r->parse(text.data(), text.data() + text.size(), &out, &err);
  };
  Json::Value j;
  CHECK(json(ExecutionTrace(), {}, j) && j["variables"].empty() && j["file"] == "dir/\"a\".py");
  CHECK(printed([] { report_summary_table(ExecutionTrace(), {}, "a.py"); }).find("No execution steps") != std::string::npos);

  // The last readable value counts; a freed or unreadable one does not hide it.
  RuntimeValue nums = array(3, "7");
  ExecutionTrace t = trace({{{"nums", nums}, {"s", prim("\"a\nb\"", "str")}, {"bad", prim("5")}},
                            {{"nums", array(3, "8")}, {"bad", prim("<read memory from 0x1 failed>")}}});
  t.steps.back().var_scope_names = {{"nums", "f"}};
  RenderPlan p;
  p.vars = {{"nums", Layout::ARRAY, Display::STRUCTURE, -1, 0.5f}, {"s", Layout::SCALAR, Display::INDEX_MARKER, 0}, {"bad", Layout::SCALAR, Display::WATCH}};
  p.primary = 0;
  RenderPlan q = p;
  q.vars.erase(q.vars.begin() + 1);
  CHECK(json(t, {p, q}, j));
  CHECK(j["total_steps"].asInt() == 2 && j["primary_var"] == "nums" && j["variable_count"].asInt() == 3);
  for (const Json::Value &v : j["variables"]) {
    if (v["name"] == "nums") CHECK(v["value"] == "[8, 8, 8]" && v["scope"] == "f");
    if (v["name"] == "bad") CHECK(v["value"] == "5");
    if (v["name"] == "s") CHECK(v["value"] == "\"a\nb\"" && !v.isMember("scope"));
  }
  CHECK(j["structure_graph"]["nodes"].size() == 3 && j["structure_graph"]["edges"].empty());
  CHECK(json(t, {}, j) && j["primary_var"] == "" && j["plan"].empty());   // no plans: still a summary

  // Long values are cut, but never inside a character.
  for (size_t pad = 0; pad < 4; ++pad) {
    std::string text(pad, 'x');
    for (int i = 0; i < 40; ++i) text += "é😀";
    const std::string table = printed([&] { report_summary_table(trace({{{"s", prim(text, "str")}}}), {}, "a.py"); });
    CHECK(table.find("...") != std::string::npos && valid_utf8(table));
  }

  char tmpl[] = "/tmp/crix_test_XXXXXX";
  const int fd = mkstemp(tmpl);
  CHECK(fd >= 0);
  close(fd);
  CHECK(export_trace_json(t, tmpl));
  unlink(tmpl);
  std::cerr << "  (one \"Failed to open\" is expected here)\n";
  CHECK(!export_trace_json(t, "/no/such/folder/t.json"));
  return 0;
}

}  // namespace

int run_report_tests() {
  if (test_growth() || test_summary()) return 1;
  std::cout << "  report: all checks passed\n";
  return 0;
}
