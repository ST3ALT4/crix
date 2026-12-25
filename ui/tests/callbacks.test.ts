// Functions that library code calls, sorts, rows of tables, and values that are pairs.
import { describe, expect, test } from "bun:test";
import { codeReader, listed } from "../src/callbacks";
import { elementName } from "../src/edit";
import { markCells, splitEntry } from "../src/layout";
import type { Result, Scene, Step } from "../src/protocol";
import { tell } from "../src/story";

const step = (line: number, stack: string[], vars: Record<string, string>, scenes: Scene[] = [], more: Partial<Step> = {}): Step => ({
  line, function: stack[0], scenes, watches: [], stack, vars: Object.entries(vars).map(([name, value]) => ({ name, value, type: "int" })), ...more,
});
const list = (title: string, values: string[], more: Partial<Scene> = {}): Scene =>
  ({ title, type: "vector<int>", layout: "ARRAY", cells: values.map((value) => ({ label: "", value })), pointers: [], ...more });
const grid = (title: string, rows: string[][], markers: Record<string, number> = {}, more: Partial<Scene> = {}): Scene => ({
  title, type: "vector<vector<int>>", layout: "GRID", cells: [], pointers: [], rows: rows.length, cols: rows[0].length,
  nodes: rows.flatMap((r, i) => r.map((label, c) => ({ id: `${i},${c}`, label }))), rowMarkers: Object.entries(markers).map(([label, at]) => ({ label, at })), ...more,
});
const run = (language: string, code: string, steps: Step[]) => tell({ type: "result", function: "f", language, code, steps } as Result);
const told = (language: string, code: string, steps: Step[]) => run(language, code, steps).map((m) => (m.key ? "* " : "") + m.text);

describe("sorts", () => {
  const cpp = "void f(vector<vector<int>>& logs) {\n    sort(logs.begin(), logs.end(), [](auto& a, auto& b) {\n        return a[1] < b[1];\n    });\n    int n = 0;\n}";
  const before = [["2", "6"], ["1", "3"]], after = [["1", "3"], ["2", "6"]];
  const compare = (a: string, b: string) => step(3, ["operator()", "f"], { a, b }, [list("a", a.slice(1, -1).split(", ")), list("b", b.slice(1, -1).split(", "))]);
  test("with an inline comparator: one key step, and each call is a call of its own", () => {
    expect(told("cpp", cpp, [step(2, ["f"], { logs: "?" }, [grid("logs", before)]), compare("[1, 3]", "[2, 6]"), compare("[2, 6]", "[1, 3]"),
      step(5, ["f"], { logs: "?" }, [grid("logs", after)])]))
      .toEqual(["* Start f.", "Compare a = [1, 3] with b = [2, 6].", "Compare a = [2, 6] with b = [1, 3].", "* Sort logs: [1, 3], [2, 6]."]);
  });
  test("that change nothing", () => {
    expect(told("cpp", cpp, [step(2, ["f"], {}, [grid("logs", after)]), compare("[2, 6]", "[1, 3]"), step(5, ["f"], {}, [grid("logs", after)])]).at(-1))
      .toBe("* logs was already in order.");
  });
  test("Python empties the list meanwhile: that is not told", () => {
    const code = "def f(xs):\n    xs.sort(key=lambda x: -x)\n    return xs\n";
    const xs = (...v: string[]) => [list("xs", v, { type: "list" })];
    expect(told("python", code, [step(2, ["f"], {}, xs("1", "3", "2")), step(2, ["<lambda>", "f"], { x: "1" }, xs()), step(2, ["f"], {}, xs(), { returned: "-1" }),
      step(2, ["<lambda>", "f"], { x: "3" }, xs()), step(2, ["f"], {}, xs(), { returned: "-3" }), step(3, ["f"], {}, xs("3", "2", "1"))]))
      .toEqual(["* Start f.", "Work out the sort key of x = 1.", "", "Work out the sort key of x = 3.", "", "* Sort xs: 3, 2, 1."]);
  });
  test("a debugger that stops on the line again does not make it sorted already", () => {
    const code = "fn f(mut v: Vec<i32>) {\n    v.sort_by(|a, b| b.cmp(a));\n    g();\n}";
    const v = (...x: string[]) => [list("v", x)];
    expect(told("rust", code, [step(2, ["f"], { v: "?" }, v("1", "2")), step(2, ["f"], { v: "?" }, v("1", "2")), step(2, ["f"], { v: "?" }, v("2", "1")), step(3, ["f"], { v: "?" }, v("2", "1"))]))
      .toEqual(["* Start f.", "", "", "* Sort v: 2, 1."]);
  });
  test("are recognised in every language, and only when they take the whole list", () => {
    const how = (language: string, line: string) => codeReader(line, language).sortsAll(1, "xs");
    for (const [l, line] of [["cpp", "sort(xs.begin(), xs.end());"], ["cpp", "std::sort(xs.rbegin(), xs.rend());"], ["cpp", "ranges::sort(xs);"], ["c", "qsort(xs, n, sizeof(int), cmp);"],
      ["python", "xs.sort()"], ["python", "xs = sorted(xs, key=len)"], ["rust", "xs.sort_unstable_by_key(|p| p.0);"], ["go", "sort.Slice(xs, func(i, j int) bool {"], ["go", "sort.Ints(xs)"]])
      expect([line, how(l, line)]).toEqual([line, "only"]);
    for (const [l, line] of [["cpp", "sort(xs.begin() + 1, xs.end());"], ["cpp", "sort(ys.begin(), ys.end());"], ["python", "ys = sorted(xs)"], ["go", "sort.Ints(xs[1:])"], ["cpp", "// sort(xs.begin(), xs.end());"], ["python", "a.xs.sort()"]])
      expect([line, how(l, line)]).toEqual([line, null]);
    expect(how("cpp", "if (n > 1) sort(xs.begin(), xs.end());")).toBe("maybe"); // it may not have run
  });
  test("long lists are cut at a whole item", () => {
    expect(listed(["1", "2"])).toBe("1, 2");
    expect(listed(Array(50).fill("[10, 20]"), 30)).toBe("[10, 20], [10, 20], [10, 20], …");
    expect(listed(["x".repeat(100)])).toBe("");
  });
});

describe("who calls a function", () => {
  const is = (language: string, code: string, name: string, line: number, from: number) => codeReader(code, language).callback(name, line, from) !== null;
  test("the library", () => {
    expect(is("cpp", "bool cmp(int a, int b) {\n  return a > b;\n}\nvoid f() {\n  sort(v.begin(), v.end(), cmp);\n}", "cmp", 2, 5)).toBe(true);
    expect(is("cpp", "auto cmp = [](int a, int b) {\n  return a > b;\n};\npriority_queue<int, vector<int>, decltype(cmp)> q(cmp);\nq.push(3);", "operator()", 2, 5)).toBe(true);
    expect(is("python", "def key(w):\n    return len(w)\nxs = sorted(xs, key=key)", "key", 2, 3)).toBe(true);
    expect(is("go", "sort.Slice(xs, func(i, j int) bool {\n\treturn xs[i] < xs[j]\n})", "main.f.func1", 2, 1)).toBe(true);
    expect(is("cpp", "struct C { bool operator()(int a, int b) {\n  return a > b;\n} };\nset<int, C> s;\ns.insert(3);", "operator()", 2, 5)).toBe(true);
  });
  test("the answer itself", () => {
    const dfs = "function<void(int)> dfs = [&](int u) {\n  if (u > 0)\n    dfs(u - 1);\n};\ndfs(n);";
    expect([is("cpp", dfs, "operator()", 2, 5), is("cpp", dfs, "operator()", 2, 3)]).toEqual([false, false]);
    expect(is("cpp", "auto go = [&](auto&& self, int u) -> void {\n  self(self, u - 1);\n};\ngo(go, n);", "operator()", 2, 2)).toBe(false);
    expect(is("cpp", "int x = [&]() {\n  return 3;\n}();", "operator()", 2, 1)).toBe(false);
    expect(is("python", "def dfs(u):\n    return u\nx = max(dfs(a), dfs(b))", "dfs", 2, 3)).toBe(false);
    expect(is("go", "var dfs func(int)\ndfs = func(u int) {\n\tdfs(u - 1)\n}\ndfs(n)", "main.f.func1", 3, 5)).toBe(false);
    expect(is("cpp", "ops['+'] = [](int a, int b) {\n  return a + b;\n};\nx = ops[c](a, b);", "operator()", 2, 4)).toBe(false);
    expect(is("cpp", "Trie t;\nt.add(w);", "Trie", 1, 1)).toBe(false); // a constructor: not certain, so as before
  });
  test("the answer's own calls inside a callback stay key steps", () => {
    const code = "def dfs(u):\n    return u\ndef f(n):\n    s = sum(dfs(x) for x in n)\n    return s\n";
    expect(told("python", code, [step(4, ["f"], {}), step(4, ["<genexpr>", "f"], {}), step(2, ["dfs", "<genexpr>", "f"], { u: "1" }),
      step(4, ["<genexpr>", "f"], {}, [], { returned: "1" }), step(4, ["f"], {}, [], { returned: "None" }), step(5, ["f"], { s: "1" })]))
      .toEqual(["* Start f.", "", "* Call dfs with u = 1.", "* dfs(u = 1) gives back 1.", "", "* s is 1."]);
  });
});

describe("rows of a table", () => {
  const rows = [["1", "3"], ["1", "5"]];
  const code = "void f() {\n  int right = 0;\n  right++;\n  right++;\n  g();\n}";
  const at = (line: number, right: string) => step(line, ["f"], { right }, [grid("logs", rows, Number(right) < 2 ? { right: Number(right) } : {})]);
  test("a marker is told like a position, past the end too", () => {
    expect(told("cpp", code, [at(2, "77"), at(3, "0"), at(4, "1"), at(5, "2")]))
      .toEqual(["* Start f.", "* right starts at row 0 (1, 3).", "* right moves to row 1 (1, 5).", "* right is now past the last row of logs."]);
  });
  test("not when it finds a cell together with a column", () => {
    const cell = (line: number, right: string) => step(line, ["f"], { right }, [grid("logs", rows, { right: 0 }, { focusRow: 0, focusCol: 0, focusNames: ["right", "c"] })]);
    expect(told("cpp", code, [cell(2, "77"), cell(3, "0"), cell(4, "1")]).at(-1)).toBe("right goes from 0 to 1.");
  });
});

describe("pairs and structs", () => {
  test("are one value", () => {
    expect(splitEntry("(1, 2): 3")).toEqual({ key: "(1, 2)", value: "3" });
    expect(splitEntry("{x: 1, y: 2}")).toBeNull();
    expect(splitEntry("('a: b', 1)")).toBeNull();
    expect(splitEntry("('a)', 1): (2, 3)")).toEqual({ key: "('a)', 1)", value: "(2, 3)" });
    expect([splitEntry("'a: b': 1"), splitEntry("7: [1]"), splitEntry("7")]).toEqual([{ key: "'a: b'", value: "1" }, { key: "7", value: "[1]" }, null]);
    const set = (v: string) => list("s", [v], { layout: "MAP_SET" });
    expect(markCells(set("{x: 1, y: 3}"), set("{x: 1, y: 2}"))[0]).toMatchObject({ changed: true });
    expect(markCells(set("{x: 1, y: 3}"), set("{x: 1, y: 2}"))[0].prev).toBeUndefined(); // another one, not the same changed
  });
  test("cannot be changed as a number", () => {
    for (const type of ["vector<pair<int, int>>", "pair<char, int>[3]"])
      expect(elementName(list("q", ["(10, 0)"], { type }), step(1, ["f"], { q: "?" }), "cpp", 0, "(10, 0)")).toBeNull();
    expect(elementName(list("s", ["("], { type: "std::string" }), step(1, ["f"], { s: "?" }), "cpp", 0, "(")).toBe("s[0]");
  });
  test("come and go in a list", () => {
    const code = "void f() {\n  q.push_back({10, 0});\n  g();\n}";
    expect(told("cpp", code, [step(2, ["f"], {}, [list("q", [])]), step(3, ["f"], {}, [list("q", ["(10, 0)"])])])[1]).toBe("* Add (10, 0) to q.");
  });
});

test("an element written through an index, with its calculation", () => {
  const code = "def f(n):\n    ans[idx] = n - active\n    g()\n";
  const vars = { n: "3", active: "2", idx: "0" };
  expect(run("python", code, [step(2, ["f"], vars, [list("ans", ["0", "0"])]), step(3, ["f"], vars, [list("ans", ["1", "0"])])])[1])
    .toMatchObject({ text: "ans[0] becomes 1 (it was 0).", why: "3 − 2 = 1", key: true });
});
