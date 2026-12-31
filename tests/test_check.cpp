// Programs that read stdin, and what crix --doctor says.
#include "check.h"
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

namespace {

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
  if (test_comments() || test_doctor()) return 1;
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
