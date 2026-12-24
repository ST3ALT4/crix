import { expect, test } from "bun:test";
import { assigned, condition, parameters, parseValue, returned, workOut, type Value } from "../src/expr";

const vars = new Map<string, Value>(Object.entries({
  nums: [-1, 0, 3, 5, 9, 12], mid: 2, left: 0, right: 5, target: 9, s: "abca", seen: ["a", "b"],
  dp: [[1, 1], [1, 2]], i: 1, j: 1, node: { val: 7, left: null, right: { val: 8, left: null, right: null } }, stack: [],
}));
const work = (code: string, language = "cpp") => {
  const w = workOut(code, vars, language);
  return w && [w.text, w.value];
};

test("values as debuggers show them", () => {
  expect(parseValue("[1, -2, [3]]")).toEqual([1, -2, [3]]);
  expect(parseValue("{left: None, right: {val: 1}, val: 20}")).toEqual({ left: null, right: { val: 1 }, val: 20 });
  expect(parseValue("\"a, b\"")).toBe("a, b");
  expect(parseValue("0x0000000000000000")).toBe(null);
  expect(parseValue("0x00007ffe")).toBeUndefined();
  expect(parseValue("[1, 2, ...")).toBeUndefined();
});

test("conditions with values in place of names", () => {
  expect(work("nums[mid] < target")).toEqual(["3 < 9", true]);
  expect(work("left <= right && nums[mid] == target")).toEqual(["0 ≤ 5 and 3 = 9", false]);
  expect(work("s[left] == s[3]")).toEqual(["'a' = 'a'", true]);
  expect(work("s[i] not in seen", "python")).toEqual(["'b' not in seen", false]);
  expect(work("!node->left")).toEqual(["not null", true]);
  expect(work("node.right.val > len(nums)", "python")).toEqual(["8 > 6", true]);
  expect(work("stack.empty()")).toEqual(["true", true]);
});

test("arithmetic follows the language", () => {
  expect(work("left + (right - left) / 2")).toEqual(["0 + (5 − 0) / 2", 2]);
  expect(work("(left + right) / 2", "python")).toEqual(["(0 + 5) / 2", 2.5]);
  expect(work("(left + right) // 2", "python")).toEqual(["(0 + 5) / 2", 2]);
  expect(work("dp[i-1][j] + dp[i][j-1]")).toEqual(["1 + 1", 2]);
  expect(work("max(left, right - left + 1)")).toEqual(["max(0, 5 − 0 + 1)", 6]);
});

test("what it does not understand gives nothing", () => {
  for (const code of ["foo(1)", "nums[99] < 1", "unknown > 1", "a ? b : c", "nums", "x = 3", "1 / 0", "mid +"])
    expect(work(code) === null || typeof work(code)![1] === "object").toBe(true);
});

test("answers of the function's own calls", () => {
  const answers = [1, 2];
  const w = workOut("1 + max(self.maxDepth(root.left), self.maxDepth(root.right))", vars, "python",
    (n) => (n === "maxDepth" ? answers.shift() : undefined));
  expect(w).toMatchObject({ text: "1 + max(1, 2)", value: 3 });
});

test("parts of lines", () => {
  expect(condition("  } else if (a[i] < (b + 1)) { x(); }", "c")).toEqual({ kind: "if", code: "a[i] < (b + 1)" });
  expect(condition("while lo <= hi:", "python")).toEqual({ kind: "while", code: "lo <= hi" });
  expect(condition("if let Some(x) = y {", "rust")).toBeNull();
  expect(assigned("int mid = left + 1;", "mid", "cpp")).toBe("left + 1");
  expect(assigned("best += x;  // sum", "best", "cpp")).toBe("best + (x)");
  expect(assigned("if (mid == 3) return;", "mid", "cpp")).toBeNull();
  expect(assigned("dp[i][j] = dp[i-1][j] + 1;", "dp", "cpp")).toBe("dp[i-1][j] + 1");
  expect(returned("if (!root) return 0;", "cpp")).toBe("0");
  expect(parameters("int f(vector<int>& nums, int k = 2) {", "f", "cpp")).toEqual(["nums", "k"]);
  expect(parameters("def dfs(self, u: Dict[int, int], v=0):", "dfs", "python")).toEqual(["u", "v"]);
  expect(parameters("function<void(int)> go = [&](TreeNode* n, int d) {", "go", "cpp")).toEqual(["n", "d"]);
});
