// Programs that read stdin, and the search for an input on which an answer fails.
#include "check.h"
#include "check/input_maker.h"
#include "common/doctor.h"
#include "crix_process.h"
#include "runtime/harness_code.h"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <thread>

using namespace crix::check;

namespace {

std::vector<long long> numbers(const std::string &s) {
  std::istringstream in(s);
  std::vector<long long> out;
  for (long long n; in >> n;) out.push_back(n);
  return out;
}

// Made inputs keep to what the example shows.
int test_inputs_like_stdin() {
  Rng rng(1);
  std::string error;
  const auto edges = like_stdin("5 3\n1 2\n3 4\n2 4\n", 0, error), tree = like_stdin("5\n1 2\n1 3\n3 4\n3 5\n", 0, error);
  const auto list = like_stdin("5\n10 20 30 20 7\n", 0, error), tests = like_stdin("2\n3\n1 2 3\n1\n5\n", 0, error);
  const auto grid = like_stdin("3 4\n.A..\n###.\n..B.\n", 0, error), queries = like_stdin("4 2\n3 1 7 5\n1 3\n2 4\n", 0, error);
  CHECK(edges && tree && list && tests && grid && queries && error.empty());
  for (int size = 1; size < 9; ++size)
    for (int k = 0; k < 30; ++k) {
      std::vector<long long> v = numbers(edges->make(rng, size, false));
      CHECK(v.size() == 2 + 2 * static_cast<size_t>(v[1]));
      for (size_t i = 2; i < v.size(); i += 2) CHECK(v[i] >= 1 && v[i] <= v[0] && v[i + 1] >= 1 && v[i + 1] <= v[0] && v[i] != v[i + 1]);

      v = numbers(tree->make(rng, size, false));
      CHECK(v.size() == 1 + 2 * static_cast<size_t>(v[0] - 1));
      std::vector<long long> root(static_cast<size_t>(v[0]) + 1);
      for (size_t i = 0; i < root.size(); ++i) root[i] = static_cast<long long>(i);
      for (size_t i = 1; i < v.size(); i += 2) {   // joins two parts each time: no circle
        const long long a = root[static_cast<size_t>(v[i])], b = root[static_cast<size_t>(v[i + 1])];
        CHECK(a != b);
        for (long long &r : root) if (r == a) r = b;
      }

      v = numbers(list->make(rng, size, false));
      CHECK(v.size() == 1 + static_cast<size_t>(v[0]));
      v = numbers(tests->make(rng, size, false));
      CHECK(v[0] == 1 && v.size() == 2 + static_cast<size_t>(v[1]));

      std::istringstream in(grid->make(rng, size, false));
      size_t n, m, a = 0, b = 0;
      in >> n >> m;
      std::string row;
      size_t rows = 0;
      for (; in >> row; ++rows) {
        CHECK(row.size() == m);
        a += static_cast<size_t>(std::count(row.begin(), row.end(), 'A'));
        b += static_cast<size_t>(std::count(row.begin(), row.end(), 'B'));
      }
      CHECK(rows == n && a == 1 && b == 1);

      v = numbers(queries->make(rng, size, false));
      CHECK(v.size() == 2 + static_cast<size_t>(v[0] + 2 * v[1]));
      for (size_t i = 2 + static_cast<size_t>(v[0]); i < v.size(); i += 2) CHECK(v[i] >= 1 && v[i] <= v[i + 1] && v[i + 1] <= v[0]);
    }
  // A number of vertices never gets large, unlike the other numbers.
  const auto weighted = like_stdin("3 2\n1 2 50\n2 3 7\n", 1000000000, error);
  long long largest = 0;
  for (int k = 0; k < 300; ++k) {
    const std::vector<long long> v = numbers(weighted->make(rng, 8, k % 3 == 0));
    CHECK(v[0] <= 13);
    for (size_t i = 4; i < v.size(); i += 3) largest = std::max(largest, v[i]);
  }
  CHECK(largest > 1000000);
  CHECK(!like_stdin("", 0, error) && !error.empty());
  CHECK(!like_stdin("2\n0.5 1.25\n", 0, error) && !error.empty());
  return 0;
}

int test_inputs_like_arguments() {
  Rng rng(1);
  std::string error;
  const auto made = [&](const char *example, bool loose, const std::set<std::string> &trees = {}) {
    std::vector<Json::Value> out;
    const auto maker = like_arguments(parse_example_inputs(example), trees, 0, error);
    for (int size = 1; maker && size < 9; ++size)
      for (int k = 0; k < 30; ++k) {
        Json::Value args(Json::objectValue), v;
        for (const TestInput &i : parse_example_inputs(maker->make(rng, size, loose))) {
          std::istringstream in("[" + i.value + "]");
          in >> v;
          args[i.name] = v[0];
        }
        out.push_back(args);
      }
    return out;
  };
  bool unsorted = false;
  for (const auto &a : made("nums = [2,7,11,15], target = 9", false)) {
    CHECK(a["nums"].size() >= 1 && a["target"].isInt());
    for (Json::ArrayIndex i = 1; i < a["nums"].size(); ++i) CHECK(a["nums"][i - 1].asInt() < a["nums"][i].asInt());
  }
  for (const auto &a : made("nums = [2,7,11,15], target = 9", true))
    for (Json::ArrayIndex i = 1; i < a["nums"].size(); ++i) unsorted |= a["nums"][i - 1].asInt() > a["nums"][i].asInt();
  CHECK(unsorted);
  for (const auto &a : made("n = 4, edges = [[0,1],[1,2],[1,3]]", false)) {
    CHECK(static_cast<int>(a["edges"].size()) == a["n"].asInt() - 1);
    for (const auto &e : a["edges"]) CHECK(e[0].asInt() >= 0 && e[0].asInt() < a["n"].asInt() && e[1].asInt() >= 0 && e[1].asInt() < a["n"].asInt());
  }
  for (const auto &a : made("grid = [[\"1\",\"0\",\"1\"],[\"0\",\"1\",\"1\"]]", false))
    for (const auto &row : a["grid"]) CHECK(row.size() == a["grid"][0].size() && (row[0] == "0" || row[0] == "1"));
  for (const auto &a : made("a = [3,1,2], b = [9,9,4]", false)) CHECK(a["a"].size() == a["b"].size());
  bool with_null = false;
  for (const auto &a : made("root = [3,9,20,null,null,15,7]", false, {"root"})) {
    CHECK(a["root"].empty() || (!a["root"][0].isNull() && !a["root"][a["root"].size() - 1].isNull()));
    for (const auto &v : a["root"]) with_null |= v.isNull();
  }
  CHECK(with_null);
  CHECK(!made("x = 18446744073709551615", false).empty() || !error.empty());   // too large to count with
  for (const auto &a : made("s = \"([]{})\"", false)) CHECK(a["s"].asString().find_first_not_of("([]{})") == std::string::npos);
  return 0;
}

int test_comments() {
  // The page and VS Code read them too, in code of their own: the same cases for all three.
  Json::Value cases;
  std::ifstream(std::string(CRIX_TEST_FIXTURE_DIR) + "/example_comments.json") >> cases;
  CHECK(cases.size() > 5);
  for (const Json::Value &c : cases) {
    HarnessLanguage lang{};
    CHECK(harness_language_from_name(c["language"].asString(), lang));
    const bool right = is_program(c["code"].asString(), lang) == c["is_program"].asBool() && stdin_in_comment(c["code"].asString()) == c["stdin"].asString();
    if (!right) std::cerr << "  " << c["name"].asString() << "\n";
    CHECK(right);
  }
  CHECK(stdin_in_comment("// CSES\n// stdin: 3\n// 1 2 3\nint main() {}\n") == "3\n1 2 3\n");
  CHECK(stdin_in_comment("# stdin:\n# 2 2\n# #.\n# ..\n\n# more\n") == "2 2\n#.\n..\n" && stdin_in_comment("int main() {}").empty());
  CHECK(expected_in_comment("// input: n = 1\n// output: [0, 1]\n") == "[0, 1]" && expected_in_comment("int output;").empty());
  using L = HarnessLanguage;
  CHECK(is_program("#include <cstdio>\nint main() {\n}\n", L::CPP) && !is_program("int f(int n) { return n; }", L::CPP) && !is_program("// int main() {}\nint f() { return 1; }", L::C));
  CHECK(is_program("n = int(input())\nprint(n)\n", L::PYTHON) && is_program("def main():\n    pass\nmain()\n", L::PYTHON));
  CHECK(!is_program("import sys\nclass Solution:\n    def f(self, n):\n        print(n)\n", L::PYTHON) && !is_program("def f(n):\n    return n\n", L::PYTHON));
  CHECK(is_program("package main\nfunc main() {\n}\n", L::GO) && is_program("fn main() {\n}\n", L::RUST) && !is_program("fn f(n: i32) -> i32 { n }", L::RUST));

  const crix::harness::GlobalNames names("int dist[9], other;\nvoid relax(int u) { dist[u] = 1; }\nint main() { relax(1); }\n", L::CPP);
  CHECK(names.used_by("relax", "dist") && names.used_by("main", "dist") && !names.used_by("main", "other") && names.used_by("lambda", "other"));
  const crix::harness::GlobalNames script("import sys\nn, m = 1, 2\ng: list = []\nif n == 3:\n    m = 4\ndef f():\n    k = 1\n    return n\nx.y = 2\n", L::PYTHON);
  CHECK((script.set_at_top() == std::vector<std::string>{"n", "m", "g"}));
  return 0;
}

// The VS Code extension puts the lines with "  $ " into a terminal.
int test_doctor() {
  std::ostringstream out;
  const bool ready = crix::print_doctor(out, {}, "python");
  CHECK(out.str().find("Python") != std::string::npos && (ready || !crix::sandbox_problem().empty() || out.str().find("\n  $ ") != std::string::npos));
  return 0;
}

bool can_run(const std::string &language) {
  if (language == "python") return crix::program_exists("python3");
  if (language == "go") return crix::program_exists("go") && crix::program_exists("dlv");
  return crix::program_exists("lldb-dap") && crix::program_exists(language == "rust" ? "rustc" : "clang++");
}

Json::Value message(const char *type, const std::string &language, const std::string &code, const std::string &input, bool program) {
  Json::Value m;
  m["type"] = type;
  m["language"] = language;
  m["code"] = code;
  m[program ? "stdin" : "input"] = input;
  return m;
}

Json::Value run(const Json::Value &m) {
  Crix crix({"--stdio"});
  crix.send(m);
  return crix.next({"result", "error"}, 120);
}

// stdin, output and global variables, in every language.
struct Program { const char *language, *code, *input, *output, *global, *value; };
const Program PROGRAMS[] = {
    {"c", "#include <stdio.h>\nint seen[100005];\nvoid mark(int i) {\n  seen[i] = i;\n}\nint main() {\n  int n;\n  scanf(\"%d\", &n);\n  for (int i = 1; i <= n; i++)\n    mark(i);\n  printf(\"%d\\n\", seen[n]);\n}\n",
     "3\n", "3\n", "seen", "[0, 1, 2, 3, 0, 0, 0, 0]"},
    {"cpp", "#include <iostream>\n#include <vector>\nusing namespace std;\nvector<int> a;\nint main() {\n  ios::sync_with_stdio(false);\n  cin.tie(nullptr);\n  int n;\n  cin >> n;\n  a.resize(n);\n"
            "  for (int& x : a)\n    cin >> x;\n  cout << a[0] + a[1] << \"\\n\";\n  return 0;\n}\n", "2\n4 5\n", "9\n", "a", "[4, 5]"},
    {"python", "import sys\ninput = sys.stdin.readline\nn = int(input())\nbest = [0] * n\ndef put(i):\n    best[i] = i * i\n    return i\nfor i in range(n):\n    put(i)\nprint(best[-1])\n", "3", "4\n", "best", "[0, 1, 4]"},
    {"go", "package main\n\nimport \"fmt\"\n\nvar sum int\n\nfunc main() {\n\tvar n int\n\tfmt.Scan(&n)\n\tfor i := 1; i <= n; i++ {\n\t\tsum += i\n\t}\n\tfmt.Println(sum)\n}\n", "3\n", "6\n", "sum", "6"},
    {"rust", "use std::io::*;\nfn main() {\n    let mut s = String::new();\n    stdin().read_to_string(&mut s).unwrap();\n    let n: i32 = s.trim().parse().unwrap();\n    println!(\"{}\", n * 2);\n}\n", "21\n", "42\n", "", ""},
};

int check_program(const Program &p) {
  if (!can_run(p.language)) return 0;
  const Json::Value r = run(message("run", p.language, p.code, p.input, true));
  std::string output, value;
  for (const Json::Value &s : r["steps"]) {
    output += s["stdout"].asString();
    for (const Json::Value &v : s["vars"])
      if (v["name"] == p.global) value = v["value"].asString();
  }
  if (r["type"] == "result" && r["stdin"] == p.input && output == p.output && value == p.value && !r.isMember("ended")) return 0;
  std::cerr << "a program in " << p.language << ": " << r["message"] << r["ended"] << " printed " << output << ", " << p.global << " = " << value << "\n";
  return 1;
}

}  // namespace

int run_check_tests() {
  if (test_inputs_like_stdin() || test_inputs_like_arguments() || test_comments() || test_doctor()) return 1;
  std::vector<std::function<int()>> all;
  for (const Program &p : PROGRAMS) all.push_back([&p] { return check_program(p); });
  std::atomic<size_t> next{0};
  std::atomic<int> failed{0};
  std::vector<std::thread> workers;
  for (unsigned i = 0; i < std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u); ++i)
    workers.emplace_back([&] {
      for (size_t k; (k = next++) < all.size();) failed += all[k]();
    });
  for (auto &w : workers) w.join();
  if (failed) return 1;
  std::cout << "[Test] All check tests passed\n";
  return 0;
}
