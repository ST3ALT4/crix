import { expect, test } from "bun:test";
import { readdirSync, readFileSync } from "node:fs";
import { asked, fill, functions, joined, pasted, splitInputs } from "../src/args";
import { inputInComment } from "../src/draft";

const cpp = `class Solution {
    int help(int a) { return a; }
public:
    // int no(int x) {
    vector<int> countServers(int n, vector<vector<int>>& logs, int x, const std::vector<int> &queries) {
        sort(logs.begin(), logs.end(), [](auto& a, auto& b) { return a[1] < b[1]; });
        if (n) { return helper(x); }
    }
    vector<int> helper(int x) { return {}; }
};`;
const names = (code: string, l: string, given = "") => functions(code, l, splitInputs(given)).map((f) => f.name);

test("the functions of an answer, the one LeetCode calls first", () => {
  expect(names(cpp, "cpp")).toEqual(["countServers", "helper"]);
  expect(functions(cpp, "cpp")[0].params).toEqual([
    { name: "n", type: "int", optional: false }, { name: "logs", type: "vector<vector<int>>", optional: false },
    { name: "x", type: "int", optional: false }, { name: "queries", type: "vector<int>", optional: false }]);
  expect(names("class Solution:\n    def twoSum(self, nums: List[int], t: int = 3) -> int:\n        def go(i):\n            pass\n        return 1\n\ndef out(): pass", "python")).toEqual(["twoSum"]);
  expect(functions("def f(self, nums: List[int], t: int = 3): pass", "python")[0].params)
    .toEqual([{ name: "nums", type: "List[int]", optional: false }, { name: "t", type: "int", optional: true }]);
  expect(functions("func f(a, b int, m map[string]int) int {\n}", "go")[0].params.map((p) => p.type)).toEqual(["int", "int", "map[string]int"]);
  expect(names("impl Solution {\n  fn h(a: i32) -> i32 { a }\n  pub fn two_sum(nums: Vec<i32>, t: i32) -> Vec<i32> { Self::h(t) }\n}", "rust")).toEqual(["two_sum"]);
  expect(names("struct ListNode { int val; };\nint f(int* a, int aSize);\nint f(int* a, int aSize) { return g(1); }", "c")).toEqual(["f"]);
  expect(names("int a(int x) { return x; }\nint b(int y) { return y; }", "c", "x = 1")).toEqual(["a", "b"]);
  expect(names("int x = 1;", "c")).toEqual([]);
});

test("the arguments that need a box", () => {
  const of = (code: string, l: string, given = "") => asked(functions(code, l)[0], l, splitInputs(given)).map((p) => p.name);
  expect(of("int* f(int** grid, int gridSize, int* gridColSize, int windowSize, int* returnSize) { }", "c")).toEqual(["grid", "windowSize"]);
  expect(of("bool hasCycle(ListNode *head) { }", "cpp")).toEqual(["head", "pos"]);
  expect(of("bool f(ListNode *head) { }", "cpp")).toEqual(["head"]);
  expect(of("bool f(ListNode *head) { }", "cpp", "head = [1], pos = 0")).toEqual(["head", "pos"]);
});

test("a whole test case in one paste", () => {
  const { params } = functions(cpp, "cpp")[0];
  const none = ["", "", "", ""], all = ["3", "[[1,3],[2,6]]", "5", "[10,11]"];
  expect(pasted("3\n[[1,3],\n[2,6]]\n5\n[10,11]", params, none, 2)).toEqual(["3", "[[1,3],\n[2,6]]", "5", "[10,11]"]);
  expect(pasted("3\n[[1,3],[2,6]]\n5\n[10,11]\n4\n[]\n1\n[]", params, none, 0)).toEqual(all);
  expect(pasted("Input: n = 3, logs = [[1,3],[2,6]], x = 5, queries = [10,11]\nOutput: [1,2]", params, none, 1)).toEqual(all);
  expect(pasted("a = 3, b = [[1,3],[2,6]], c = 5, d = [10,11]", params, none, 1)).toEqual(all);
  expect(pasted("x = 7", params, all, 0)).toEqual(["3", "[[1,3],[2,6]]", "7", "[10,11]"]);
  expect(pasted("5\n[1]", params, all, 2)).toEqual(["3", "[[1,3],[2,6]]", "5", "[1]"]);
  expect(pasted("[1,2]", params, all, 3)).toBeNull();
});

test("values by name, else in order, and back to text", () => {
  const { params } = functions("int f(string s, char c, int k) { }", "cpp")[0];
  expect(fill(params, splitInputs('c = "a", s = "x, y = 1"\nk = 2'))).toEqual(['"x, y = 1"', '"a"', "2"]);
  expect(fill(params, splitInputs("s = q, k = 2"))).toEqual(["q", "", "2"]);
  expect(joined(params, ["a b", "'c'", " 2 "])).toBe('s = "a b", c = "c", k = 2');
});

test("every example's comment fills its boxes", () => {
  const dir = `${import.meta.dir}/../../examples`;
  const kinds: Record<string, string> = { py: "python", cpp: "cpp", c: "c", rs: "rust", go: "go" };
  let seen = 0;
  for (const file of readdirSync(dir)) {
    const language = kinds[file.split(".").at(-1)!];
    const code = language ? readFileSync(`${dir}/${file}`, "utf8") : "";
    const given = splitInputs(inputInComment(code));
    if (!given.length) continue;
    ++seen;
    const fn = functions(code, language, given)[0];
    const params = fn && asked(fn, language, given);
    expect([file, params?.length, params && fill(params, given)]).toEqual([file, given.length, given.map((g) => g.value)]);
  }
  expect(seen).toBeGreaterThan(5);
});
