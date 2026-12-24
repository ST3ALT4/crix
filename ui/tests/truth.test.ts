// Sentences must be true: each of these once was not.
import { describe, expect, test } from "bun:test";
import { literal } from "../src/edit";
import { assigned, parseValue, show, wentIn, workOut, type Value } from "../src/expr";
import type { Result, Scene, Step } from "../src/protocol";
import { tell, withMembers } from "../src/story";

const step = (line: number, vars: Record<string, string>, more: Partial<Step> = {}): Step => ({
  line, function: "f", scenes: [], watches: [], stack: ["f"], vars: Object.entries(vars).map(([name, value]) => ({ name, value })), ...more,
});
const run = (language: string, code: string, steps: Step[], more: Partial<Result> = {}) =>
  tell({ type: "result", function: "f", language, code, steps, ...more });
const vars = (o: Record<string, Value>) => new Map(Object.entries(o));

describe("values", () => {
  test("escapes keep their meaning", () => {
    expect([parseValue("'\\0'"), parseValue("'\\n'"), parseValue("'\\x41'"), parseValue("'\\\\'")]).toEqual(["\0", "\n", "A", "\\"]);
    expect([show("\0"), show("\n")]).toEqual(["'\\0'", "'\\n'"]);
    expect(workOut("c == 'n'", vars({ c: "\n" }), "cpp")?.value).toBe(false);
    expect(workOut("!c", vars({ c: "\0" }), "c")?.value).toBe(true);
  });
  test("numbers too large to be exact are not used", () => expect(parseValue("9007199254740993")).toBeUndefined());
});

describe("C's numbers", () => {
  const types = new Map([["a", "std::vector<int>"], ["x", "double"], ["k", "int"], ["big", "long long"]]);
  const out = (code: string, v: Record<string, Value>) => workOut(code, vars(v), "cpp", undefined, types)?.value;
  test("give no answer where the language's differs", () => {
    expect(out("k < a.size()", { k: -1, a: [1, 2] })).toBeUndefined();
    expect(out("a.size() - 1", { a: [] })).toBeUndefined();
    expect(out("k + 1 > 0", { k: 2147483647 })).toBeUndefined();
  });
  test("and one where it is the same", () => {
    expect(out("k < a.size()", { k: 1, a: [1, 2] })).toBe(true);
    expect(out("big + 1", { big: 2147483647 })).toBe(2147483648);
    expect(out("x / 2", { x: 7 })).toBe(3.5);
  });
});

describe("and / or", () => {
  test("do not look past what decides them", () => {
    const w = workOut("r < 0 || r >= 2 || g[r][c] == 0", vars({ r: 2, c: 0, g: [[1], [1]] }), "cpp");
    expect(w).toMatchObject({ value: true, deciding: { text: "2 ≥ 2" } });
    expect(workOut("i < n && xs[i] > 0", vars({ i: 2, n: 2, xs: [1, 1] }), "rust")?.value).toBe(false);
    expect(workOut("s[i] != '\\0'", vars({ i: 2, s: "ab" }), "c")?.value).toBe(false);
  });
  test("are not counted together when mixed", () => {
    const code = "int f(int k, int a) {\n  if (k == 105 || k > 3 && a == 9) {\n    k = 1;\n  }\n  return k;\n}";
    const story = run("cpp", code, [step(2, { k: "6", a: "1" }), step(5, { k: "6", a: "1" })]);
    expect(story[1].text).toBe("Is the whole condition true? No.");
  });
});

describe("the line that ran next", () => {
  const nothing = () => undefined;
  const went = (code: string, from: number, to: number, language = "cpp") => wentIn(code.split("\n"), from, to, language, nothing);
  test("tells which way a condition went", () => {
    const braces = "if (a) {\n  b;\n} else {\n  c;\n}\nd;";
    expect([went(braces, 1, 2), went(braces, 1, 4), went(braces, 1, 6), went(braces, 1, 1)]).toEqual([true, false, false, null]);
    expect([went("if (a)\n  b;\nc;", 1, 2), went("if (a)\n  b;\nc;", 1, 3), went("if (a)\n{\n  b;\n}\nc;", 1, 3)]).toEqual([true, false, true]);
    expect([went("if a:\n    b\n\nc", 1, 2, "python"), went("if a:\n    b\n\nc", 1, 4, "python")]).toEqual([true, false]);
    expect([went("if (a) return 1;\nb;\n}", 1, 2), went("if (a) return 1;\nb;\n}", 1, 3), went("if (a) return 1;\n}", 1, 2)]).toEqual([false, true, null]);
    expect(went("if (a) b(); // }", 1, 2)).toBeNull();
  });
  test("silences an answer it does not confirm", () => {
    const code = "int f(int a) {\n  if (a < 5) {\n    a = 1;\n  }\n  return a;\n}";
    expect(run("cpp", code, [step(2, { a: "3" }), step(5, { a: "3" })])[1].text).toBe("");
    expect(run("cpp", code, [step(2, { a: "7" }), step(5, { a: "7" })])[1].text).toBe("Is 7 < 5? No.");
  });
  test("a condition is not judged again after a call from its line", () => {
    const code = "def f(g, n):\n    if g == 1: n += 1; dfs(g)\n    return n\n";
    const story = run("python", code, [step(2, { g: "1", n: "0" }), step(9, { g: "0" }, { stack: ["dfs", "f"] }), step(2, { g: "0", n: "1" }), step(3, { g: "0", n: "1" })]);
    expect(story[2].text).toContain("n went from 0 to 1.");
    expect(story[3].text).toBe("");
  });
  test("a loop that never runs does not end", () => {
    const code = "def f(n):\n    while n > 0:\n        n -= 1\n    return n\n";
    expect(run("python", code, [step(2, { n: "0" }), step(4, { n: "0" })])[1].text).toBe("The loop does not start: 0 > 0 is not true.");
    expect(run("python", code, [step(2, { n: "1" }), step(3, { n: "1" }), step(2, { n: "0" }), step(4, { n: "0" })])[3].text).toBe("The loop ends: 0 > 0 is not true any more.");
  });
});

describe("changes", () => {
  const scene = (layout: string, values: string[], type = "list"): Scene => ({ title: "q", type, layout, cells: values.map((value) => ({ label: "", value })), pointers: [] });
  const change = (line: string, layout: string, before: string[], after: string[], type?: string) =>
    run("python", `def f(q):\n    ${line}\n    return\n`, [step(2, { q: "?" }, { scenes: [scene(layout, before, type)] }), step(3, { q: "?" }, { scenes: [scene(layout, after, type)] })])[1].text;
  test("name the end the code works on", () => {
    expect(change("q.popleft()", "QUEUE", ["1", "1", "2"], ["1", "2"])).toBe("Take 1 from the front of q.");
    expect(change("q.pop()", "QUEUE", ["1", "1"], ["1"])).toBe("Take 1 from the back of q.");
    expect(change("q.append(1)", "QUEUE", ["1"], ["1", "1"])).toBe("1 joins the back of q.");
    expect(change("q.insert(0, 9)", "STACK", ["1"], ["9", "1"])).toBe("9 joins the front of q.");
    expect(change("q.pop(0)", "STACK", ["1", "2"], ["2"])).toBe("Take 1 from the front of q.");
    expect(change("q[0] += 1; q[1] -= 1", "ARRAY", ["3", "4"], ["4", "3"])).not.toContain("Swap");
  });
  test("a row that leaves a table", () => {
    const grid = (rows: string[][]): Scene => ({ ...scene("GRID", []), rows: rows.length, cols: 2, nodes: rows.flatMap((r, i) => r.map((label, c) => ({ id: `${i},${c}`, label }))) });
    const story = run("python", "def f(q):\n    a, b = q.pop()\n    return\n", [step(2, {}, { scenes: [grid([["x", "1"], ["y", "2"]])] }), step(3, {}, { scenes: [grid([["x", "1"]])] })]);
    expect(story[1]).toMatchObject({ text: "Take the row y, 2 out of q.", key: true });
  });
  test("fields of self and this are variables", () => {
    expect(withMembers([{ name: "self", value: "{best: 3, root: {val: 1}}" }])).toEqual([{ name: "self.best", value: "3", member: true }]);
    const code = "def f(self, x):\n    self.best = max(self.best, x)\n    return\n";
    const story = run("python", code, [step(2, { self: "{best: 3}", x: "6" }), step(3, { self: "{best: 6}", x: "6" })]);
    expect(story[1]).toMatchObject({ text: "self.best goes from 3 to 6.", why: "max(3, 6) = 6", key: true });
  });
  test("a range loop's variable has no value before its body", () => {
    const code = "int f(vector<int>& a) {\n  for (int c : a) {\n    g(c);\n  }\n}";
    const story = run("cpp", code, [step(2, {}), step(2, { c: "32767" }), step(3, { c: "1" })]);
    expect(story.map((m) => m.text).join(" ")).not.toContain("32767");
    expect(story[2].text).toBe("c is 1.");
  });
  test("Python's // divides", () => expect(assigned("mid = (l + r) // 2  # half", "mid", "python")).toBe("(l + r) // 2"));
});

test("how a run ended is told at its last step", () => {
  const code = "def f(n):\n    a = 1\n    return a[5]\n", steps = [step(2, { n: "1" }), step(3, { n: "1", a: "1" })];
  const last = (ended: Result["ended"]) => run("python", code, steps, { ended }).at(-1)!;
  expect(last({ how: "crashed", line: 3, reason: "IndexError: out of range" })).toMatchObject({ text: "a is 1. The program crashes on line 3: IndexError: out of range.", key: true });
  expect(last({ how: "stalled", line: 3 }).text).toContain("endless loop");
  expect(last({ how: "step limit", line: 3 }).text).toContain("after 2 steps");
});

test("an edit keeps the kind of its variable", () => {
  expect(literal("7.5", "7", "cpp", "double")).toEqual({ value: "7.5" });
  expect(literal("it\\'s", "'it\\'s'", "python")).toEqual({ value: "'it\\'s'" });
  expect(literal("\\n", "'a'", "cpp")).toEqual({ value: "'\\n'" });
});
