// Harnesses (src/runtime/harness_generator.cpp): real LeetCode-style
// answers in every language are wrapped, compiled and run. A toolchain that is
// not installed skips its cases.
#include "check.h"
#include "runtime/harness_code.h"
#include "common/subprocess.h"
#include "common/temp_files.h"
#include "runtime/harness_generator.h"
#include "common/compiler_helper.h"

#include <tuple>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

std::string run(const std::string &cmd, int &status) {
  std::string out;
  FILE *p = popen((cmd + " 2>&1").c_str(), "r");
  if (!p) { status = -1; return out; }
  std::array<char, 512> buf{};
  while (fgets(buf.data(), buf.size(), p)) out += buf.data();
  status = pclose(p);
  return out;
}

struct Case {
  crix::SourceLanguage lang;
  const char *tool;            // toolchain that must be on PATH
  const char *code;
  const char *inputs;          // LeetCode example input line
  const char *expect_fn;       // entry function the harness must pick
  const char *expect_output;   // substring of stdout ("" = only exit 0)
};

int check_case(const Case &c) {
  if (!crix::program_exists(c.tool)) {
    std::cout << "  skip " << c.expect_fn << ": " << c.tool << " not on PATH\n";
    return 0;
  }
  HarnessSpec spec;
  spec.language = c.lang;
  spec.function_body = c.code;
  spec.inputs = parse_example_inputs(c.inputs);
  const GeneratedHarness h = generate_harness(spec);
  if (!h.success) std::cerr << "  " << c.expect_fn << ": " << h.error << "\n";
  CHECK(h.success);
  CHECK(h.function_name == c.expect_fn);

  int status = 0;
  std::string out;
  if (c.lang == crix::SourceLanguage::PYTHON) {
    out = run("timeout 20 python3 " + h.source_path, status);
  } else {
    CompiledTarget t = prepare_target(h.source_path);
    if (!t.success) std::cerr << "  " << c.expect_fn << " (" << h.source_path << ") compile:\n" << t.error_message << "\n";
    CHECK(t.success);
    out = run("timeout 20 " + t.binary_path, status);
  }
  if (status != 0) std::cerr << "  " << c.expect_fn << " (" << h.source_path << ") exit " << status << ":\n" << out << "\n";
  CHECK(status == 0);
  if (*c.expect_output && out.find(c.expect_output) == std::string::npos) {
    std::cerr << "  " << c.expect_fn << ": expected '" << c.expect_output << "' in:\n" << out << "\n";
    return 1;
  }
  std::cout << std::string("  ") + c.expect_fn + " (" + c.tool + ") ok\n";
  return 0;
}

const Case CASES[] = {
    // ── C: sizes, returnSize, lists, char grids ──
    {crix::SourceLanguage::C, "gcc",
     "int* twoSum(int* nums, int numsSize, int target, int* returnSize) {\n"
     "    int* res = (int*)malloc(2 * sizeof(int));\n"
     "    for (int i = 0; i < numsSize; i++)\n"
     "        for (int j = i + 1; j < numsSize; j++)\n"
     "            if (nums[i] + nums[j] == target) { res[0] = i; res[1] = j; *returnSize = 2; return res; }\n"
     "    *returnSize = 0;\n    return NULL;\n}",
     "nums = [2,7,11,15], target = 9", "twoSum", ""},
    {crix::SourceLanguage::C, "gcc",
     "/**\n * struct ListNode { int val; struct ListNode *next; };\n */\n"
     "struct ListNode* reverseList(struct ListNode* head) {\n"
     "    struct ListNode* prev = NULL;\n"
     "    while (head) { struct ListNode* n = head->next; head->next = prev; prev = head; head = n; }\n"
     "    return prev;\n}",
     "head = [1,2,3,4,5]", "reverseList", ""},
    {crix::SourceLanguage::C, "gcc",
     "void dfs(char** grid, int m, int n, int i, int j) {\n"
     "    if (i < 0 || j < 0 || i >= m || j >= n || grid[i][j] != '1') return;\n"
     "    grid[i][j] = '0';\n"
     "    dfs(grid, m, n, i + 1, j); dfs(grid, m, n, i - 1, j); dfs(grid, m, n, i, j + 1); dfs(grid, m, n, i, j - 1);\n}\n"
     "int numIslands(char** grid, int gridSize, int* gridColSize) {\n"
     "    int c = 0;\n"
     "    for (int i = 0; i < gridSize; i++)\n"
     "        for (int j = 0; j < gridColSize[i]; j++)\n"
     "            if (grid[i][j] == '1') { c++; dfs(grid, gridSize, gridColSize[i], i, j); }\n"
     "    return c;\n}",
     "grid = [[\"1\",\"1\",\"0\"],[\"0\",\"0\",\"1\"]]", "numIslands", ""},
    // ── C++: class Solution, trees, void methods ──
    {crix::SourceLanguage::CPP, "g++",
     "class Solution {\npublic:\n"
     "    vector<int> twoSum(vector<int>& nums, int target) {\n"
     "        unordered_map<int, int> d;\n"
     "        for (int i = 0;; ++i) {\n"
     "            int x = nums[i], y = target - x;\n"
     "            if (d.contains(y)) return {d[y], i};\n"
     "            d[x] = i;\n"
     "        }\n    }\n};",
     "nums = [2,7,11,15], target = 9", "twoSum", ""},
    {crix::SourceLanguage::CPP, "g++",
     "/**\n * Definition for a binary tree node.\n * struct TreeNode { ... };\n */\n"
     "class Solution {\npublic:\n"
     "    int maxDepth(TreeNode* root) {\n"
     "        if (!root) return 0;\n"
     "        return 1 + max(maxDepth(root->left), maxDepth(root->right));\n    }\n};",
     "root = [3,9,20,null,null,15,7]", "maxDepth", ""},
    {crix::SourceLanguage::CPP, "g++",
     "class Solution {\npublic:\n"
     "    void sortColors(vector<int>& nums) {\n"
     "        int i = -1, j = nums.size(), k = 0;\n"
     "        while (k < j) {\n"
     "            if (nums[k] == 0) swap(nums[++i], nums[k++]);\n"
     "            else if (nums[k] == 2) swap(nums[--j], nums[k]);\n"
     "            else ++k;\n        }\n    }\n};",
     "nums = [2,0,2,1,1,0]", "sortColors", ""},
    // ── Python: annotated and unannotated ──
    {crix::SourceLanguage::PYTHON, "python3",
     "# class ListNode: ...\nclass Solution:\n"
     "    def reverseList(self, head: Optional[ListNode]) -> Optional[ListNode]:\n"
     "        prev = None\n"
     "        while head:\n            head.next, prev, head = prev, head, head.next\n"
     "        return prev.val\n",
     "head = [1,2,3]", "reverseList", "__CRIX_OUTPUT__:3"},
    {crix::SourceLanguage::PYTHON, "python3",
     "class Solution:\n    def twoSum(self, nums, target):\n"
     "        d = {}\n        for i, x in enumerate(nums):\n"
     "            if target - x in d:\n                return [d[target - x], i]\n"
     "            d[x] = i\n",
     "nums = [3,2,4], target = 6", "twoSum", "__CRIX_OUTPUT__:[1, 2]"},
    {crix::SourceLanguage::PYTHON, "python3",
     "class Solution:\n    def maxDepth(self, root: Optional[TreeNode]) -> int:\n"
     "        if root is None:\n            return 0\n"
     "        return 1 + max(self.maxDepth(root.left), self.maxDepth(root.right))\n",
     "root = [3,9,20,null,null,15,7]", "maxDepth", "__CRIX_OUTPUT__:3"},
    // ── Go: imports, byte grids, trees ──
    {crix::SourceLanguage::GO, "go",
     "func twoSum(nums []int, target int) []int {\n"
     "\td := map[int]int{}\n"
     "\tfor i, x := range nums {\n"
     "\t\tif j, ok := d[target-x]; ok {\n\t\t\treturn []int{j, i}\n\t\t}\n"
     "\t\td[x] = i\n\t}\n\treturn nil\n}",
     "nums = [2,7,11,15], target = 9", "twoSum", "__CRIX_OUTPUT__:[0,1]"},
    {crix::SourceLanguage::GO, "go",
     "func numIslands(grid [][]byte) int {\n"
     "\tvar dfs func(i, j int)\n"
     "\tdfs = func(i, j int) {\n"
     "\t\tif i < 0 || j < 0 || i >= len(grid) || j >= len(grid[0]) || grid[i][j] != '1' {\n\t\t\treturn\n\t\t}\n"
     "\t\tgrid[i][j] = '0'\n\t\tdfs(i+1, j)\n\t\tdfs(i-1, j)\n\t\tdfs(i, j+1)\n\t\tdfs(i, j-1)\n\t}\n"
     "\tans := 0\n"
     "\tfor i := range grid {\n\t\tfor j := range grid[i] {\n"
     "\t\t\tif grid[i][j] == '1' {\n\t\t\t\tdfs(i, j)\n\t\t\t\tans++\n\t\t\t}\n\t\t}\n\t}\n"
     "\treturn ans\n}",
     "grid = [[\"1\",\"1\",\"0\"],[\"0\",\"0\",\"1\"]]", "numIslands", "__CRIX_OUTPUT__:2"},
    {crix::SourceLanguage::GO, "go",
     "func maxDepth(root *TreeNode) int {\n"
     "\tif root == nil {\n\t\treturn 0\n\t}\n"
     "\treturn 1 + int(math.Max(float64(maxDepth(root.Left)), float64(maxDepth(root.Right))))\n}",
     "root = [3,9,20,null,null,15,7]", "maxDepth", "__CRIX_OUTPUT__:3"},
    // ── Rust: impl Solution, explicit imports, Rc<RefCell<TreeNode>> ──
    {crix::SourceLanguage::RUST, "rustc",
     "use std::collections::HashMap;\n\nimpl Solution {\n"
     "    pub fn two_sum(nums: Vec<i32>, target: i32) -> Vec<i32> {\n"
     "        let mut d = HashMap::new();\n"
     "        for (i, &x) in nums.iter().enumerate() {\n"
     "            if let Some(&j) = d.get(&(target - x)) { return vec![j as i32, i as i32]; }\n"
     "            d.insert(x, i);\n        }\n        vec![]\n    }\n}",
     "nums = [2,7,11,15], target = 9", "two_sum", ""},
    {crix::SourceLanguage::RUST, "rustc",
     "// Definition for a binary tree node.\nuse std::rc::Rc;\nuse std::cell::RefCell;\nimpl Solution {\n"
     "    pub fn max_depth(root: Option<Rc<RefCell<TreeNode>>>) -> i32 {\n"
     "        match root {\n            None => 0,\n"
     "            Some(n) => {\n                let n = n.borrow();\n"
     "                1 + Self::max_depth(n.left.clone()).max(Self::max_depth(n.right.clone()))\n"
     "            }\n        }\n    }\n}",
     "root = [3,9,20,null,null,15,7]", "max_depth", ""},
    {crix::SourceLanguage::RUST, "rustc",
     "impl Solution {\n    pub fn is_palindrome(s: String) -> bool {\n"
     "        let v: Vec<char> = s.chars().filter(|c| c.is_alphanumeric()).collect();\n"
     "        v.iter().eq(v.iter().rev())\n    }\n}",
     "s = \"A man, a plan\"", "is_palindrome", ""},
};

// Inputs at the edges. The answers check what they get: exit code 3 = wrong.
const Case EDGES[] = {
    {crix::SourceLanguage::C, "gcc", "int f(int* nums, int numsSize, int k) {\n    if (numsSize != 0 || k != INT_MIN) exit(3);\n    return 0;\n}", "nums = [], k = -2147483648", "f", ""},
    {crix::SourceLanguage::C, "gcc",
     "int f(int** grid, int gridSize, int* gridColSize) {\n    if (gridSize != 3 || gridColSize[0] != 2 || gridColSize[1] != 0 || grid[2][0] != -5) exit(3);\n    return 0;\n}",
     "grid = [[1,2],[],[-5]]", "f", ""},
    {crix::SourceLanguage::C, "gcc", "int f(int** grid, int gridSize, int* gridColSize) {\n    if (gridSize != 0) exit(3);\n    return 0;\n}", "grid = []", "f", ""},
    {crix::SourceLanguage::C, "gcc", "bool f(char* s, char c, double x, bool b) {\n    if (strcmp(s, \"a\\\"b\\\\, =\") || c != '\\'' || x != 2 || !b) exit(3);\n    return b;\n}",
     "s = \"a\\\"b\\\\, =\", c = \"'\", x = 2, b = true", "f", ""},
    {crix::SourceLanguage::C, "gcc", "int f(char** strs, int strsSize) {\n    if (strsSize != 2 || strs[0][0] || strcmp(strs[1], \"ab\")) exit(3);\n    return 0;\n}", "strs = [\"\",\"ab\"]", "f", ""},
    {crix::SourceLanguage::C, "gcc",
     "struct ListNode* f(struct ListNode** lists, int listsSize) {\n    if (listsSize != 3 || lists[0]->next->val != 4 || lists[1] || lists[2]->next) exit(3);\n    return NULL;\n}",
     "lists = [[1,4],[],[2]]", "f", ""},
    {crix::SourceLanguage::C, "gcc", "int f(struct TreeNode* root, struct ListNode* head) {\n    if (root || head) exit(3);\n    return 0;\n}", "root = [], head = []", "f", ""},
    {crix::SourceLanguage::CPP, "g++",
     "class Solution {\npublic:\n    int f(vector<string>& a, vector<vector<string>>& b, vector<vector<int>>& c, string s) {\n"
     "        if (a != vector<string>{\"\", \"x\"} || b.size() != 1 || b[0].size() != 2 || c.size() != 1 || !c[0].empty() || !s.empty()) exit(3);\n        return 0;\n    }\n};",
     "a = [\"\",\"x\"], b = [[\"p\",\"q\"]], c = [[]], s = \"\"", "f", ""},
    {crix::SourceLanguage::CPP, "g++",
     "class Solution {\npublic:\n    long long f(vector<ListNode*>& lists, TreeNode* root, long long k, double x, vector<double> xs, const vector<bool>& b) {\n"
     "        if (lists.size() != 2 || lists[0] || lists[1]->val != -1 || root->left || root->right->left->val != 0) exit(3);\n"
     "        if (k != -9007199254740993LL || x != -0.5 || xs != vector<double>{1, 2.5} || b.size() != 2 || !b[0]) exit(3);\n        return k;\n    }\n};",
     "lists = [[],[-1]], root = [1,null,2,0], k = -9007199254740993, x = -0.5, xs = [1,2.5], b = [true,false]", "f", ""},
    {crix::SourceLanguage::CPP, "g++", "class Solution {\npublic:\n    int f(string s, vector<vector<char>>& board) {\n        if (s != \"tab\\there\\r\\n\" || board[0][1] != '\\\\' || board[0][0] != '.') exit(3);\n        return 0;\n    }\n};",
     "s = \"tab\\there\\r\\n\", board = [[\".\",\"\\\\\"]]", "f", ""},
    {crix::SourceLanguage::PYTHON, "python3", "class Solution:\n    def f(self, a, b, c, d, e):\n        return [a, b, c, d, e]\n",
     "a = [], b = \"it's \\\"q\\\" é\\n\", c = -1.5, d = false, e = [[1],[]]", "f", "__CRIX_OUTPUT__:[[], \"it's \\\"q\\\" \\u00e9\\n\", -1.5, false, [[1], []]]"},
    {crix::SourceLanguage::PYTHON, "python3",
     "class Solution:\n    def f(self, root: Optional[TreeNode], head: Optional[ListNode], n: int) -> bool:\n        return root is None and head is None and n == 10 ** 18\n",
     "root = [], head = [], n = 1000000000000000000", "f", "__CRIX_OUTPUT__:true"},
    {crix::SourceLanguage::PYTHON, "python3",   // names in a docstring are no functions
     "class Solution:\n    \"\"\"\n    Like def nums(nums, k): but \"better\".\n    def g(self, nums, k):\n    \"\"\"\n    def f(self, nums: List[int], k: int) -> int:\n        return k\n",
     "nums = [1], k = 4", "f", "__CRIX_OUTPUT__:4"},
    {crix::SourceLanguage::GO, "go",
     "func f(a [][]string, b []byte, x float64, k int64, ok bool, s string) []int {\n\tif len(a) != 2 || len(a[1]) != 0 || string(b) != \"a'\" || x != 2 || k != -5 || !ok || s != \"\" {\n\t\tpanic(\"wrong\")\n\t}\n\treturn []int{}\n}",
     "a = [[\"x\",\"y\"],[]], b = [\"a\",\"'\"], x = 2, k = -5, ok = true, s = \"\"", "f", "__CRIX_OUTPUT__:[]"},
    {crix::SourceLanguage::GO, "go", "func f(root *TreeNode, lists []*ListNode) {\n\tif root != nil || len(lists) != 2 || lists[0] != nil || lists[1].Val != -3 {\n\t\tpanic(\"wrong\")\n\t}\n}",
     "root = [], lists = [[],[-3]]", "f", ""},
    {crix::SourceLanguage::RUST, "rustc",
     "impl Solution {\n    pub fn f(a: Vec<Vec<char>>, b: Vec<String>, x: f64, k: i64, head: Option<Box<ListNode>>, lists: Vec<Option<Box<ListNode>>>) -> bool {\n"
     "        assert!(a == vec![vec!['\\'', '\\\\'], vec![]] && b == [\"\", \"q\\\"\"] && x == 2.0 && k == -5 && head.is_none());\n"
     "        assert!(lists.len() == 2 && lists[0].is_none());\n        true\n    }\n}",
     "a = [[\"'\",\"\\\\\"],[]], b = [\"\",\"q\\\"\"], x = 2, k = -5, head = [], lists = [[],[1]]", "f", ""},
    {crix::SourceLanguage::RUST, "rustc", "impl Solution {\n    pub fn f(nums: &mut Vec<i32>, root: Option<Rc<RefCell<TreeNode>>>) {\n        assert!(nums.is_empty() && root.is_none());\n        nums.push(1);\n    }\n}",
     "nums = [], root = []", "f", ""},
};

// Whatever is typed as a value of whatever type: source or an error, never a crash.
int test_odd_values() {
  const std::vector<std::pair<crix::SourceLanguage, std::vector<std::string>>> types = {
      {crix::SourceLanguage::C, {"int x", "double x", "bool x", "char x", "char* x", "int* x, int xSize", "char** x, int xSize", "int** x, int xSize, int* xColSize",
                            "struct ListNode* x", "struct TreeNode* x", "struct ListNode** x, int xSize", "bool* x, int xSize", "double* x, int xSize", "FILE* x"}},
      {crix::SourceLanguage::CPP, {"int x", "double x", "bool x", "char x", "string x", "vector<int>& x", "vector<vector<char>>& x", "vector<string> x", "ListNode* x",
                              "TreeNode* x", "vector<TreeNode*> x", "vector<bool> x", "vector<double> x", "Foo x"}},
      {crix::SourceLanguage::PYTHON, {"x", "x: int", "x: float", "x: bool", "x: str", "x: List[int]", "x: List[List[str]]", "x: Optional[ListNode]", "x: Optional[TreeNode]", "x: Foo"}},
      {crix::SourceLanguage::RUST, {"x: i32", "x: f64", "x: bool", "x: char", "x: String", "x: Vec<i32>", "x: Vec<Vec<char>>", "x: Option<Box<ListNode>>",
                               "x: Option<Rc<RefCell<TreeNode>>>", "x: Vec<f64>", "x: Foo"}},
      {crix::SourceLanguage::GO, {"x int", "x float64", "x bool", "x byte", "x string", "x []int", "x [][]byte", "x *ListNode", "x *TreeNode", "x []float64", "x Foo"}}};
  const char *values[] = {"", "null", "[]", "[null]", "[[]]", "[[null]]", "{}", "{\"a\":1}", "[{\"a\":1}]", "1", "-1.5", "1e400", "99999999999999999999999", "[99999999999999999999999]",
                          "true", "\"\"", "\"abc\"", "[\"a\"]", "[1,\"a\",null,true,[2]]", "[[1],2]", "'a'", "[1,2", "]", "\"", "nan", "[1.5]", "\"\xff\"", "[true]"};
  for (const auto &[lang, params] : types)
    for (const std::string &p : params)
      for (const char *v : values) {
        HarnessSpec spec;
        spec.language = lang;
        spec.function_body = lang == crix::SourceLanguage::PYTHON ? "def f(" + p + "):\n    pass\n"
                             : lang == crix::SourceLanguage::RUST ? "fn f(" + p + ") {}\n"
                             : lang == crix::SourceLanguage::GO   ? "func f(" + p + ") {}\n"
                                                             : "void f(" + p + ") {}\n";
        spec.inputs = {{"x", "", v}};
        std::string fn, err;
        try {
          CHECK(build_harness_source(spec, fn, err).empty() == !err.empty());
        } catch (const std::exception &e) {
          std::cerr << "  f(" << p << ") with x = " << v << ": " << e.what() << "\n";
          return 1;
        }
      }
  return 0;
}

int test_example_lines() {
  auto count = [](const std::string &s) { return parse_example_inputs(s).size(); };
  CHECK(count("") == 0 && count("   \n ") == 0 && count("Input:") == 0 && count("[1,2]") == 0 && count("= 3") == 0);
  auto in = parse_example_inputs("nums = [1,2],\r\nk = 3\r\n");   // pasted from Windows
  CHECK(in.size() == 2 && in[0].value == "[1,2]" && in[1].value == "3");
  in = parse_example_inputs("board = [\r\n  [1,\r\n 2],\n  [3]\n]\nk = 3");
  CHECK(in.size() == 2 && in[1].value == "3");
  HarnessSpec spec;
  spec.language = crix::SourceLanguage::PYTHON;
  spec.function_body = "def f(board, k):\n    pass\n";
  spec.inputs = in;
  std::string fn, err;
  CHECK(build_harness_source(spec, fn, err).find("board = [[1, 2], [3]]") != std::string::npos);
  in = parse_example_inputs("s = \"a = 1, b = 2\", t = \"]\", u = \"\\\\\", v = 1");   // signs inside strings
  CHECK(in.size() == 4 && in[0].value == "\"a = 1, b = 2\"" && in[1].value == "\"]\"" && in[2].value == "\"\\\\\"" && in[3].value == "1");
  in = parse_example_inputs("nums=[1],k=2");
  CHECK(in.size() == 2 && in[0].name == "nums" && in[1].value == "2");
  in = parse_example_inputs("input: a = 1, 2, 3");
  CHECK(in.size() == 1 && in[0].value == "1, 2, 3");

  CHECK(example_in_comment("").empty() && example_in_comment("// input:").empty() && example_in_comment("int input = 3;").empty());
  CHECK(example_in_comment("x\r\n\t//Input:  k = 1 \r\n// input: k = 2\r\n") == "k = 1");   // the first one
  CHECK(example_in_comment("# input: k = 1") == "k = 1");
  return 0;
}

int test_signatures() {
  auto entry = [](crix::SourceLanguage l, const std::string &code, const std::string &input, const std::string &name = "") {
    HarnessSpec s;
    s.language = l;
    s.function_body = code;
    s.function_name = name;
    s.inputs = parse_example_inputs(input);
    std::string fn, err;
    return build_harness_source(s, fn, err).empty() ? "error: " + err : fn;
  };
  using H = crix::SourceLanguage;
  // comments, strings, calls, constructors and lambdas are not the entry
  CHECK(entry(H::CPP, "// int g(int k) { }\n/* int h(int k) { } */\nclass Solution {\npublic:\n    Solution() {}\n    int f(int k) {\n        auto go = [&](int k) { return k; };\n"
                      "        if (k) { return go(k); }\n        return 0;\n    }\n};", "k = 1") == "f");
  CHECK(entry(H::C, "static int help(int a, int b) { return a; }\nint f(int k)\n{\n    return help(k, 1);\n}", "k = 1") == "f");
  CHECK(entry(H::PYTHON, "def f(k: int = 3, *args) -> int:\n    s = 'def g(k):'\n    return k", "k = 1") == "f");
  CHECK(entry(H::GO, "func (s *S) k(k int) {}\nfunc f(a, b int, s string) {}", "a = 1, b = 2, s = \"x\"") == "f");
  CHECK(entry(H::RUST, "impl Solution {\n    fn f<T: Ord>(mut k: i32) -> i32 { k }\n}", "k = 1") == "f");
  // a wanted name, also in the other spelling; one that is not there
  CHECK(entry(H::RUST, "fn a(k: i32) {}\nfn two_sum(k: i32) {}", "k = 1", "twoSum") == "two_sum");
  CHECK(entry(H::RUST, "fn a(k: i32) {}", "k = 1", "b") == "error: function 'b' not found");
  // names that differ are filled in order; too few inputs are an error
  CHECK(entry(H::PYTHON, "def f(a, b):\n    pass\n", "x = 1, y = 2") == "f");
  CHECK(entry(H::PYTHON, "def f(a, b):\n    pass\n", "a = 1").find("'b'") != std::string::npos);
  for (const char *none : {"", "x = 3\n", "def", "def f", "def f(", "def f(a", "class Solution:\n    pass\n"}) CHECK(entry(H::PYTHON, none, "a = 1").rfind("error: ", 0) == 0);
  for (const char *none : {"int", "int f(", "int f(int a", "int f(int a)", "int f(int a);", "}{", "/*", "\"", "'", "int main() { return 0; }"})
    CHECK(entry(H::CPP, none, "a = 1").rfind("error: ", 0) == 0);

  for (const auto &[name, ok] : std::vector<std::pair<const char *, bool>>{{"C", true}, {"C++", true}, {"Python", true}, {"RS", true}, {"golang", false}, {"", false}, {"java", false}}) {
    H l;
    CHECK(crix::language_from_name(name, l) == ok);
  }
  return 0;
}

}  // namespace

int run_harness_gen_tests() {
  std::cout << "[Test] Running HarnessGenerator multi-language tests...\n";

  // Example input lines, commas inside values included.
  {
    auto in = parse_example_inputs("nums = [2,7,11,15], target = 9");
    CHECK(in.size() == 2 && in[0].name == "nums" && in[0].value == "[2,7,11,15]" && in[1].value == "9");
    in = parse_example_inputs("s = \"a, b\", k = 2");
    CHECK(in.size() == 2 && in[0].value == "\"a, b\"" && in[1].name == "k");
    in = parse_example_inputs("grid = [[\"1\",\"0\"],[\"0\",\"1\"]]");
    CHECK(in.size() == 1 && in[0].value == "[[\"1\",\"0\"],[\"0\",\"1\"]]");
  }
  {
    auto in = parse_example_inputs("Input: nums = [1,\n2]\nk = 3\n");   // pasted over several lines
    CHECK(in.size() == 2 && in[0].name == "nums" && in[1].name == "k" && in[1].value == "3");
  }
  // Answer files: the input comes from a comment line or a testcase JSON.
  {
    char tmpl[] = "/tmp/crix_test_XXXXXX";
    const char *tmp = mkdtemp(tmpl);
    CHECK(tmp);
    const std::string dir = tmp;
    auto load = [&](const std::string &name, const std::string &text, HarnessSpec &spec) {
      const std::string path = dir + "/" + name;
      std::ofstream(path) << text;
      std::string err;
      const bool ok = load_answer(path, spec, err);
      std::remove(path.c_str());
      return ok && err.empty();
    };
    HarnessSpec py, go, cpp, json, bad;
    const bool a = load("a.py", "# 1. Title\n# input: nums = [1,2], k = 3\ndef f(nums, k):\n    return k\n", py);
    const bool b = load("a.go", "func f(k int) int { return k }\n", go);
    const bool c = load("a.cc", "// input: k = 1\nint f(int k) { return k; }\n", cpp);
    const bool d = load("a.json", R"({"language":"rust","code":"fn f(k: i32) {}","example":"k = 1"})", json);
    const bool e = load("a.txt", "int f();", bad), g = load("b.c", " \n", bad);
    rmdir(tmp);
    CHECK(a && py.language == crix::SourceLanguage::PYTHON && py.inputs.size() == 2 && py.inputs[1].value == "3");
    CHECK(b && go.language == crix::SourceLanguage::GO && go.inputs.empty());
    CHECK(c && cpp.language == crix::SourceLanguage::CPP && cpp.inputs.size() == 1);
    CHECK(d && json.language == crix::SourceLanguage::RUST && json.inputs.size() == 1);
    CHECK(!e && !g);   // not an answer; no code
  }
  // The entry function is matched to the input names, not taken first.
  {
    HarnessSpec spec;
    spec.language = crix::SourceLanguage::PYTHON;
    spec.function_body = "class Solution:\n    def helper(self, a):\n        return a\n"
                         "    def search(self, nums: List[int], target: int) -> int:\n        return self.helper(0)\n";
    spec.inputs = parse_example_inputs("nums = [1,2], target = 2");
    std::string fn, err;
    CHECK(!build_harness_source(spec, fn, err).empty());
    CHECK(fn == "search");
    spec.inputs = parse_example_inputs("nums = [1,2]");   // a missing parameter is an error
    CHECK(build_harness_source(spec, fn, err).empty() && !err.empty());
    // In C too, though sizes and returnSize are filled in.
    spec.language = crix::SourceLanguage::C;
    spec.function_body = "int* twoSum(int* nums, int numsSize, int target, int* returnSize) { return 0; }";
    err.clear();
    CHECK(build_harness_source(spec, fn, err).empty() && err.find("'target'") != std::string::npos);
    spec.inputs = parse_example_inputs("nums = [1,2], target = 2");
    CHECK(!build_harness_source(spec, fn, err).empty());
  }

  {
    HarnessSpec spec;
    std::string fn, err;
    spec.inputs = parse_example_inputs("n = 1");
    for (const auto &[lang, code, why] : {std::tuple{crix::SourceLanguage::GO, "package main\n\nfunc f(n int) int {\n\treturn n\n}\n", "package"},
                                          std::tuple{crix::SourceLanguage::GO, "func f(n int) int {\n\treturn n\n}\nfunc main() {\n}\n", "own main"},
                                          std::tuple{crix::SourceLanguage::RUST, "fn f(n: i32) -> i32 { n }\nfn main() {}\n", "own main"}}) {
      spec.language = lang;
      spec.function_body = code;
      CHECK(build_harness_source(spec, fn, err).empty() && err.find(why) != std::string::npos);
    }
  }
  // Lambdas the debugger must be told to stop in.
  CHECK(crix::harness::lambda_lines("int t = [] () {\n  return 1;\n}();\nint f(int n) {\n  int a[3] = {};\n  auto g = [&](int k) -> int {\n    // why\n    return a[k];\n  };\n"
                     "  auto h = [](int k) { return k; };\n  return g(a[0]) + h(n);\n}\n") == std::vector<int>{8});
  if (test_example_lines() || test_signatures() || test_odd_values()) return 1;

  // Compilers take their time: a few at once.
  std::vector<const Case *> all;
  for (const Case &c : CASES) all.push_back(&c);
  for (const Case &c : EDGES) all.push_back(&c);
  std::atomic<size_t> next{0};
  std::atomic<int> failed{0};
  std::vector<std::thread> workers;
  for (unsigned i = 0; i < std::clamp(std::thread::hardware_concurrency() / 2, 1u, 6u); ++i)
    workers.emplace_back([&] {
      for (size_t k; (k = next++) < all.size();) failed += check_case(*all[k]);
    });
  for (auto &w : workers) w.join();
  if (failed) return 1;
  std::cout << "[Test] All HarnessGenerator tests passed successfully!\n";
  return 0;
}
