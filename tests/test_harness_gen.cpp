// Harnesses (src/runtime/harness_generator.cpp): real LeetCode-style
// answers in every language are wrapped, compiled and run. A toolchain that is
// not installed skips its cases.
#include "runtime/harness_generator.h"
#include "common/compiler_helper.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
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
  for (std::string dir; std::getline(ss, dir, ':');)
    if (!dir.empty() && access((dir + "/" + exe).c_str(), X_OK) == 0) return true;
  return false;
}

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
  HarnessLanguage lang;
  const char *tool;            // toolchain that must be on PATH
  const char *code;
  const char *inputs;          // LeetCode example input line
  const char *expect_fn;       // entry function the harness must pick
  const char *expect_output;   // substring of stdout ("" = only exit 0)
};

int check_case(const Case &c) {
  if (!on_path(c.tool)) {
    std::cout << "  skip " << c.expect_fn << ": " << c.tool << " not on PATH\n";
    return 0;
  }
  HarnessSpec spec;
  spec.language = c.lang;
  spec.function_body = c.code;
  spec.inputs = parse_example_inputs(c.inputs);
  GeneratedHarness h = generate_harness(spec);
  if (!h.success) std::cerr << "  " << c.expect_fn << ": " << h.error << "\n";
  CHECK(h.success);
  CHECK(h.function_name == c.expect_fn);

  int status = 0;
  std::string out;
  if (c.lang == HarnessLanguage::PYTHON) {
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
  std::cout << "  " << c.expect_fn << " (" << c.tool << ") ok\n";
  std::remove(h.source_path.c_str());
  return 0;
}

const Case CASES[] = {
    // ── C: sizes, returnSize, lists, char grids ──
    {HarnessLanguage::C, "gcc",
     "int* twoSum(int* nums, int numsSize, int target, int* returnSize) {\n"
     "    int* res = (int*)malloc(2 * sizeof(int));\n"
     "    for (int i = 0; i < numsSize; i++)\n"
     "        for (int j = i + 1; j < numsSize; j++)\n"
     "            if (nums[i] + nums[j] == target) { res[0] = i; res[1] = j; *returnSize = 2; return res; }\n"
     "    *returnSize = 0;\n    return NULL;\n}",
     "nums = [2,7,11,15], target = 9", "twoSum", ""},
    {HarnessLanguage::C, "gcc",
     "/**\n * struct ListNode { int val; struct ListNode *next; };\n */\n"
     "struct ListNode* reverseList(struct ListNode* head) {\n"
     "    struct ListNode* prev = NULL;\n"
     "    while (head) { struct ListNode* n = head->next; head->next = prev; prev = head; head = n; }\n"
     "    return prev;\n}",
     "head = [1,2,3,4,5]", "reverseList", ""},
    {HarnessLanguage::C, "gcc",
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
    {HarnessLanguage::CPP, "g++",
     "class Solution {\npublic:\n"
     "    vector<int> twoSum(vector<int>& nums, int target) {\n"
     "        unordered_map<int, int> d;\n"
     "        for (int i = 0;; ++i) {\n"
     "            int x = nums[i], y = target - x;\n"
     "            if (d.contains(y)) return {d[y], i};\n"
     "            d[x] = i;\n"
     "        }\n    }\n};",
     "nums = [2,7,11,15], target = 9", "twoSum", ""},
    {HarnessLanguage::CPP, "g++",
     "/**\n * Definition for a binary tree node.\n * struct TreeNode { ... };\n */\n"
     "class Solution {\npublic:\n"
     "    int maxDepth(TreeNode* root) {\n"
     "        if (!root) return 0;\n"
     "        return 1 + max(maxDepth(root->left), maxDepth(root->right));\n    }\n};",
     "root = [3,9,20,null,null,15,7]", "maxDepth", ""},
    {HarnessLanguage::CPP, "g++",
     "class Solution {\npublic:\n"
     "    void sortColors(vector<int>& nums) {\n"
     "        int i = -1, j = nums.size(), k = 0;\n"
     "        while (k < j) {\n"
     "            if (nums[k] == 0) swap(nums[++i], nums[k++]);\n"
     "            else if (nums[k] == 2) swap(nums[--j], nums[k]);\n"
     "            else ++k;\n        }\n    }\n};",
     "nums = [2,0,2,1,1,0]", "sortColors", ""},
    // ── Python: annotated and unannotated ──
    {HarnessLanguage::PYTHON, "python3",
     "# class ListNode: ...\nclass Solution:\n"
     "    def reverseList(self, head: Optional[ListNode]) -> Optional[ListNode]:\n"
     "        prev = None\n"
     "        while head:\n            head.next, prev, head = prev, head, head.next\n"
     "        return prev.val\n",
     "head = [1,2,3]", "reverseList", "__CRIX_OUTPUT__:3"},
    {HarnessLanguage::PYTHON, "python3",
     "class Solution:\n    def twoSum(self, nums, target):\n"
     "        d = {}\n        for i, x in enumerate(nums):\n"
     "            if target - x in d:\n                return [d[target - x], i]\n"
     "            d[x] = i\n",
     "nums = [3,2,4], target = 6", "twoSum", "__CRIX_OUTPUT__:[1, 2]"},
    {HarnessLanguage::PYTHON, "python3",
     "class Solution:\n    def maxDepth(self, root: Optional[TreeNode]) -> int:\n"
     "        if root is None:\n            return 0\n"
     "        return 1 + max(self.maxDepth(root.left), self.maxDepth(root.right))\n",
     "root = [3,9,20,null,null,15,7]", "maxDepth", "__CRIX_OUTPUT__:3"},
    // ── Go: imports, byte grids, trees ──
    {HarnessLanguage::GO, "go",
     "func twoSum(nums []int, target int) []int {\n"
     "\td := map[int]int{}\n"
     "\tfor i, x := range nums {\n"
     "\t\tif j, ok := d[target-x]; ok {\n\t\t\treturn []int{j, i}\n\t\t}\n"
     "\t\td[x] = i\n\t}\n\treturn nil\n}",
     "nums = [2,7,11,15], target = 9", "twoSum", "__CRIX_OUTPUT__:[0,1]"},
    {HarnessLanguage::GO, "go",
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
    {HarnessLanguage::GO, "go",
     "func maxDepth(root *TreeNode) int {\n"
     "\tif root == nil {\n\t\treturn 0\n\t}\n"
     "\treturn 1 + int(math.Max(float64(maxDepth(root.Left)), float64(maxDepth(root.Right))))\n}",
     "root = [3,9,20,null,null,15,7]", "maxDepth", "__CRIX_OUTPUT__:3"},
    // ── Rust: impl Solution, explicit imports, Rc<RefCell<TreeNode>> ──
    {HarnessLanguage::RUST, "rustc",
     "use std::collections::HashMap;\n\nimpl Solution {\n"
     "    pub fn two_sum(nums: Vec<i32>, target: i32) -> Vec<i32> {\n"
     "        let mut d = HashMap::new();\n"
     "        for (i, &x) in nums.iter().enumerate() {\n"
     "            if let Some(&j) = d.get(&(target - x)) { return vec![j as i32, i as i32]; }\n"
     "            d.insert(x, i);\n        }\n        vec![]\n    }\n}",
     "nums = [2,7,11,15], target = 9", "two_sum", ""},
    {HarnessLanguage::RUST, "rustc",
     "// Definition for a binary tree node.\nuse std::rc::Rc;\nuse std::cell::RefCell;\nimpl Solution {\n"
     "    pub fn max_depth(root: Option<Rc<RefCell<TreeNode>>>) -> i32 {\n"
     "        match root {\n            None => 0,\n"
     "            Some(n) => {\n                let n = n.borrow();\n"
     "                1 + Self::max_depth(n.left.clone()).max(Self::max_depth(n.right.clone()))\n"
     "            }\n        }\n    }\n}",
     "root = [3,9,20,null,null,15,7]", "max_depth", ""},
    {HarnessLanguage::RUST, "rustc",
     "impl Solution {\n    pub fn is_palindrome(s: String) -> bool {\n"
     "        let v: Vec<char> = s.chars().filter(|c| c.is_alphanumeric()).collect();\n"
     "        v.iter().eq(v.iter().rev())\n    }\n}",
     "s = \"A man, a plan\"", "is_palindrome", ""},
};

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
    CHECK(a && py.language == HarnessLanguage::PYTHON && py.inputs.size() == 2 && py.inputs[1].value == "3");
    CHECK(b && go.language == HarnessLanguage::GO && go.inputs.empty());
    CHECK(c && cpp.language == HarnessLanguage::CPP && cpp.inputs.size() == 1);
    CHECK(d && json.language == HarnessLanguage::RUST && json.inputs.size() == 1);
    CHECK(!e && !g);   // not an answer; no code
  }
  // The entry function is matched to the input names, not taken first.
  {
    HarnessSpec spec;
    spec.language = HarnessLanguage::PYTHON;
    spec.function_body = "class Solution:\n    def helper(self, a):\n        return a\n"
                         "    def search(self, nums: List[int], target: int) -> int:\n        return self.helper(0)\n";
    spec.inputs = parse_example_inputs("nums = [1,2], target = 2");
    std::string fn, err;
    CHECK(!build_harness_source(spec, fn, err).empty());
    CHECK(fn == "search");
    spec.inputs = parse_example_inputs("nums = [1,2]");   // a missing parameter is an error
    CHECK(build_harness_source(spec, fn, err).empty() && !err.empty());
    // In C too, though sizes and returnSize are filled in.
    spec.language = HarnessLanguage::C;
    spec.function_body = "int* twoSum(int* nums, int numsSize, int target, int* returnSize) { return 0; }";
    err.clear();
    CHECK(build_harness_source(spec, fn, err).empty() && err.find("'target'") != std::string::npos);
    spec.inputs = parse_example_inputs("nums = [1,2], target = 2");
    CHECK(!build_harness_source(spec, fn, err).empty());
  }

  for (const Case &c : CASES)
    if (check_case(c)) return 1;
  std::cout << "[Test] All HarnessGenerator tests passed successfully!\n";
  return 0;
}
