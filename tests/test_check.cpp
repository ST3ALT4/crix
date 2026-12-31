// Programs that read stdin, and the search for an input on which an answer fails.
#include "check.h"
#include "check/checker.h"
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

int test_outputs() {
  CHECK(same_output("1 2\n3\n", "1 2 3", false) && !same_output("1 2", "1 3", false) && !same_output("1", "1 1", false));
  CHECK(same_output("0.3333333", "0.33333334", false) && !same_output("0.33", "0.34", false) && !same_output("10", "11", false));
  CHECK(same_output("[2, 1]", "[1,2]", true) && !same_output("[2,1]", "[1,2]", false) && same_output("[[2,1],[3]]", "[[3],[1,2]]", true));
  CHECK(same_output("null", "[]", false) && !same_output("true", "1", false) && same_output("2.0", "2", false));
  CHECK(same_output("b a", "a b", true) && !same_output("\"ab\"", "\"ba\"", false));
  // More digits than a double has.
  CHECK(!same_output("1000000000000000001", "1000000000000000002", false));
  return 0;
}

int test_reasons() {
  int line = 0;
  CHECK(crash_reason("Traceback (most recent call last):\n  File \"/t/a.py\", line 9, in <module>\n  File \"/t/a.py\", line 3, in f\n    return a[5]\n"
                     "  File \"/usr/lib/x.py\", line 77, in g\nIndexError: list index out of range\n", "/t/a.py", line) == "IndexError: list index out of range" && line == 3);
  CHECK(crash_reason("/t/a.cpp:7:12: runtime error: index 5 out of bounds for type 'int[5]'\n", "/t/a.cpp", line) == "index 5 out of bounds for type 'int[5]'" && line == 7);
  CHECK(crash_reason("==1==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x1\n    #0 0x2 in __asan (/t/a+0x9)\n    #1 0x3 in f(int) /t/a.cpp:12:5\n    #2 0x4 in main /t/a.cpp:20:3\n",
                     "/t/a.cpp", line) == "it read or wrote past the end of a list" && line == 12);
  CHECK(crash_reason("\nthread 'main' panicked at /t/a.rs:8:41:\ncalled `Option::unwrap()` on a `None` value\nnote: run with\n", "/t/a.rs", line) ==
            "called `Option::unwrap()` on a `None` value" && line == 8);
  CHECK(crash_reason("panic: runtime error: index out of range [5] with length 5\n\ngoroutine 1 [running]:\nmain.f(...)\n\t/t/a.go:4\n", "/t/a.go", line) ==
            "index out of range [5] with length 5" && line == 4);
  CHECK(crash_reason("", "/t/a.go", line).empty() && line == 0);
  return 0;
}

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
    crix::SourceLanguage lang{};
    CHECK(crix::language_from_name(c["language"].asString(), lang));
    const bool right = is_program(c["code"].asString(), lang) == c["is_program"].asBool() && stdin_in_comment(c["code"].asString()) == c["stdin"].asString();
    if (!right) std::cerr << "  " << c["name"].asString() << "\n";
    CHECK(right);
  }
  CHECK(stdin_in_comment("// CSES\n// stdin: 3\n// 1 2 3\nint main() {}\n") == "3\n1 2 3\n");
  CHECK(stdin_in_comment("# stdin:\n# 2 2\n# #.\n# ..\n\n# more\n") == "2 2\n#.\n..\n" && stdin_in_comment("int main() {}").empty());
  CHECK(expected_in_comment("// input: n = 1\n// output: [0, 1]\n") == "[0, 1]" && expected_in_comment("int output;").empty());
  using L = crix::SourceLanguage;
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
  const std::string text = out.str();
  if (const size_t install = text.find("apt-get install"); install != std::string::npos) CHECK(text.find("apt-get update") < install);
  CHECK(out.str().find("Python") != std::string::npos && (ready || !crix::sandbox_problem().empty() || out.str().find("\n  $ ") != std::string::npos));
  return 0;
}

struct Case {
  const char *name, *language, *code;
  const char *reference_language, *reference;   // "" = none
  const char *input;
  bool program;
  const char *how;      // "wrong", "crash", "endless", "" = none is found
  const char *reason;   // starts so
  int line;             // of the step it shows; 0 = any
};

const char *const BRUTE_SUM = "n = int(input())\na = list(map(int, input().split()))\n"
                              "print(max(sum(a[i:j]) for i in range(n) for j in range(i + 1, n + 1)))\n";
const char *const BRUTE_PAIR = "class Solution:\n    def twoSum(self, nums, target):\n        for i in range(len(nums)):\n            for j in range(i):\n"
                               "                if nums[i] + nums[j] == target:\n                    return [j, i]\n        return []\n";

const Case CASES[] = {
    {"a list with only negative numbers", "cpp",
     "#include <bits/stdc++.h>\nusing namespace std;\nint main() {\n  int n;\n  cin >> n;\n  int best = 0, sum = 0;\n  while (n--) {\n    int x;\n    cin >> x;\n"
     "    sum = max(0, sum + x);\n    best = max(best, sum);\n  }\n  cout << best << endl;\n}\n",
     "python", BRUTE_SUM, "8\n-1 3 -2 5 3 -5 2 2\n", true, "wrong", "", 0},
    {"overflow", "cpp", "#include <iostream>\nint main() {\n  int n, sum = 0;\n  std::cin >> n;\n  for (int x; n-- && std::cin >> x;)\n    sum += x;\n  std::cout << sum;\n}\n",
     "", "", "3\n10 70 20\n", true, "crash", "signed integer overflow", 6},
    {"one too far in C", "c", "int largest(int* nums, int numsSize) {\n    int best = nums[0];\n    for (int i = 0; i < numsSize; i++)\n        if (nums[i + 1] > best)\n            best = nums[i + 1];\n"
     "    return best;\n}\n", "", "", "nums = [3,1,2]", false, "crash", "", 4},
    {"a search that stands still", "python", "class Solution:\n    def search(self, nums, target):\n        lo, hi = 0, len(nums) - 1\n        while lo < hi:\n            mid = (lo + hi) // 2\n"
     "            if nums[mid] <= target:\n                lo = mid\n            else:\n                hi = mid - 1\n        return lo\n",
     "", "", "nums = [1,3,5], target = 1", false, "endless", "still running", 0},
    {"the example itself", "go", "func last(nums []int) int {\n\treturn nums[len(nums)]\n}\n", "", "", "nums = [1,2]", false, "crash", "index out of range [2]", 2},
    {"an empty stack in Rust", "rust", "impl Solution {\n    pub fn is_valid(s: String) -> bool {\n        let mut open = vec![];\n        for c in s.chars() {\n            if c == '(' {\n"
     "                open.push(c);\n            } else {\n                open.pop().unwrap();\n            }\n        }\n        open.is_empty()\n    }\n}\n",
     "", "", "s = \"()\"", false, "crash", "called `Option::unwrap()`", 8},
    {"the same element twice", "cpp", "vector<int> twoSum(vector<int>& nums, int target) {\n    for (int i = 0; i < nums.size(); i++)\n        for (int j = 0; j < nums.size(); j++)\n"
     "            if (nums[i] + nums[j] == target) return {min(i, j), max(i, j)};\n    return {};\n}\n",
     "python", BRUTE_PAIR, "nums = [3,2,4], target = 6", false, "wrong", "", 0},
    {"a right answer", "python", "class Solution:\n    def twoSum(self, nums, target):\n        seen = {}\n        for i, x in enumerate(nums):\n            if target - x in seen:\n"
     "                return [seen[target - x], i]\n            seen.setdefault(x, i)\n        return []\n",
     "python", BRUTE_PAIR, "nums = [2,7,11,15], target = 9", false, "", "", 0},
    {"a right answer that prints a lot", "python", "def f(n):\n    print('debug ' * 60000)\n    return n + 1\n", "python", "def f(n):\n    return n + 1\n", "n = 3", false, "", "", 0},
};

// The results of every type come out as LeetCode writes them, in each language.
struct Shown { const char *language, *code, *input, *expected; };
const Shown SHOWN[] = {
    {"cpp", "ListNode* f(ListNode* head) { return head->next; }", "head = [1,2,3]", "[2,3]"},
    {"cpp", "vector<vector<string>> f(vector<vector<char>>& g) { return {{\"a\\\"b\"}, {string(1, g[0][0])}}; }", "g = [[\"x\"]]", "[[\"a\\\"b\"],[\"x\"]]"},
    {"cpp", "void f(vector<int>& nums) { reverse(nums.begin(), nums.end()); }", "nums = [1,2]", "[2,1]"},
    {"cpp", "double f(TreeNode* root) { return root->val / 4.0; }", "root = [1]", "0.25"},
    {"c", "struct TreeNode* f(struct TreeNode* root) { return root; }", "root = [1,null,2,3]", "[1,null,2,3]"},
    {"c", "int* f(int* nums, int numsSize, int* returnSize) { *returnSize = numsSize; return nums; }", "nums = [4,5]", "[4,5]"},
    {"c", "bool f(char* s) { return s[0] == 'a'; }", "s = \"abc\"", "true"},
    {"python", "def f(root: Optional[TreeNode]):\n    return root.right", "root = [1,2,3,null,null,4]", "[3,4]"},
    {"go", "func f(g [][]byte) [][]byte {\n\treturn g\n}", "g = [[\"a\",\"b\"]]", "[[\"a\",\"b\"]]"},
    {"go", "func f(head *ListNode) *ListNode {\n\treturn head.Next\n}", "head = [1]", "[]"},
    {"rust", "impl Solution { pub fn f(root: Option<Rc<RefCell<TreeNode>>>) -> Option<Rc<RefCell<TreeNode>>> { root } }", "root = [1,null,2]", "[1,null,2]"},
    {"rust", "impl Solution { pub fn f(nums: &mut Vec<i32>) { nums.push(9); } }", "nums = [1]", "[1,9]"},
};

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

int check_case(const Case &c) {
  if (!can_run(c.language)) return 0;
  Json::Value m = message("check", c.language, c.code, c.input, c.program);
  if (*c.reference) {
    m["reference"]["language"] = c.reference_language;
    m["reference"]["code"] = c.reference;
  }
  const Json::Value r = run(m), &f = r["check"];
  const bool found = *c.how != 0;
  const Json::Value &step = r["steps"][f["step"].asUInt()];
  if (r["type"] == "result" && f["found"] == found &&
      (!found || (f["how"] == c.how && f["reason"].asString().rfind(c.reason, 0) == 0 && (c.line == 0 || step["line"] == c.line) &&
                  (f["how"] != "wrong" || (f.isMember("expected") && f["expected"] != f["got"])))))
    return 0;
  std::cerr << c.name << ": not as expected: " << json_line(f) << " " << r["input"] << r["stdin"] << r["message"] << " line " << step["line"] << "\n";
  return 1;
}

// The reason for a crash keeps to a length that can be shown, and whole characters.
int check_long_reason() {
  if (!can_run("python")) return 0;
  Task t;
  crix::language_from_name("python", t.answer.language);
  t.answer.function_body = "def f(n):\n    raise ValueError('é' * 200000)\n";
  t.answer.inputs = parse_example_inputs("n = 3");
  const Finding f = find_failure(t);
  if (f.found && f.reason.rfind("ValueError: é", 0) == 0 && f.reason.size() < 310 && f.reason.substr(f.reason.size() - 5) == "é…") return 0;
  std::cerr << "a long reason: " << f.reason.size() << " bytes " << f.error << "\n";
  return 1;
}

// The example is right if its output is the expected one, and else `got` is what came out.
int check_shown(const Shown &s) {
  if (!can_run(s.language)) return 0;
  Task t;
  crix::language_from_name(s.language, t.answer.language);
  t.answer.function_body = s.code;
  t.answer.inputs = parse_example_inputs(s.input);
  t.expected = "\"something else\"";
  const Finding f = find_failure(t);
  if (f.found && f.example && f.how == Finding::WRONG && f.got == s.expected) return 0;
  std::cerr << s.language << ": " << s.code << "\n  gives " << f.got << f.reason << f.error << ", not " << s.expected << "\n";
  return 1;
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
  if (test_outputs() || test_reasons() || test_inputs_like_stdin() || test_inputs_like_arguments() || test_comments() || test_doctor()) return 1;
  std::vector<std::function<int()>> all;
  for (const Case &c : CASES) all.push_back([&c] { return check_case(c); });
  for (const Program &p : PROGRAMS) all.push_back([&p] { return check_program(p); });
  for (const Shown &s : SHOWN) all.push_back([&s] { return check_shown(s); });
  all.push_back(check_long_reason);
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
