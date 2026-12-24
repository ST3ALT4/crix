// Unusual input for the page: empty, broken, huge or odd values.
import { describe, expect, test } from "bun:test";
import { canEdit, editsAt, elementName, literal, unedited, withEdit, withoutEdit } from "../src/edit";
import { assigned, condition, parameters, parseValue, returned, show, workOut, type Value } from "../src/expr";
import { walks, withGraphs } from "../src/graph";
import { extentOf, layoutCells, markCells, shorten } from "../src/layout";
import { changedCells, draw, groups } from "../src/linked";
import { clampStep, stepDuration } from "../src/playback";
import type { Edit, Result, Scene, Step } from "../src/protocol";
import { stops, tell } from "../src/story";

const step = (line: number, vars: Record<string, string>, more: Partial<Step> = {}): Step => ({
  line, function: "f", scenes: [], watches: [], stack: ["f"], vars: Object.entries(vars).map(([name, value]) => ({ name, value })), ...more,
});
const cells = (title: string, layout: string, values: string[], more: Partial<Scene> = {}): Scene =>
  ({ title, type: "list", layout, cells: values.map((value) => ({ label: "", value })), pointers: [], ...more });
const run = (code: string, steps: Step[], more: Partial<Result> = {}): Result => ({ type: "result", function: "f", language: "python", code, steps, ...more });
const texts = (r: Result) => tell(r).map((m) => m.text);

describe("values", () => {
  test("of every kind, empty ones too", () => {
    for (const [text, value] of [["[]", []], ["{}", []], ["''", ""], ["[[], []]", [[], []]], ["  7 ", 7], ["-0.5", -0.5], ["True", true], ["false", false],
      ["nullptr", null], ["nil", null], ["'\\''", "'"], ["\"a]b\"", "a]b"], ["[None, 1]", [null, 1]]] as [string, Value][])
      expect(parseValue(text)).toEqual(value);
  });
  test("that are cut off or unknown are not guessed", () => {
    for (const text of ["", " ", "[", "[1", "[1 2]", "{a: 1", "\"abc", "'", "1 2", "0x7ffe", "<unavailable>", "1e5", "nan", "?", "[1, ?]", "]"]) expect(parseValue(text)).toBeUndefined();
  });
  test("are shown as a reader writes them", () => {
    expect([show(null), show(true), show("a"), show(""), show("ab"), show(-1.5), show([1])]).toEqual(["null", "true", "'a'", "\"\"", "\"ab\"", "-1.5", ""]);
  });
});

describe("expressions", () => {
  const vars = new Map<string, Value>(Object.entries({ a: 7, b: -2, z: 0, xs: [3, 4], none: [], s: "ab", c: "a", n: null, t: true }));
  const value = (code: string, language = "cpp") => workOut(code, vars, language)?.value;
  test("negative numbers divide as the language does", () => {
    expect([value("b / 7"), value("a / b"), value("a % b"), value("b % a")]).toEqual([-0, -3, 1, -2]);
    expect([value("a // b", "python"), value("a % b", "python"), value("b % a", "python"), value("a / b", "python")]).toEqual([-4, -1, 5, -3.5]);
    expect([workOut("a / z", vars, "c"), workOut("a % z", vars, "python"), workOut("a // z", vars, "python")]).toEqual([null, null, null]);
  });
  test("order of operations", () => {
    expect([value("1 + 2 * 3"), value("(1 + 2) * 3"), value("10 - 3 - 2"), value("8 / 4 / 2"), value("-a + 1"), value("- - a")]).toEqual([7, 9, 5, 1, -6, 7]);
    expect([value("1 < 2 && 2 < 1 || t"), value("not t or z == 0", "python"), value("1 < a < 5", "python"), value("!t")]).toEqual([true, true, false, false]);
  });
  test("indexes at and past the ends", () => {
    expect([value("xs[-1]", "python"), value("xs[0]"), value("s[1]")]).toEqual([4, 3, "b"]);
    for (const code of ["xs[2]", "xs[-1]", "none[0]", "xs[s]", "n[0]", "a[0]", "xs["]) expect(workOut(code, vars, "cpp")).toBeNull();
    expect(workOut("xs[-3]", vars, "python")).toBeNull();
  });
  test("characters count as numbers, but not in Python", () => {
    expect(value("c - 'a'")).toBe(0);
    expect(workOut("c - 'a'", vars, "python")).toBeNull();
    expect(value("s + c", "python")).toBe("aba");
    expect(value("n == None", "python")).toBe(true);
    expect(value("a is not None", "python")).toBe(true);
  });
  test("nonsense is refused, quickly", () => {
    for (const code of ["", " ", "(", ")", "a b", "a +", "&& a", "a ? 1 : 2", "a; b", "\"open", "max()", "max(1)", "xs.pop()", "xs.nope", "a.b", "é", "len()", "*a", "x".repeat(5000)])
      expect(workOut(code, vars, "cpp")).toBeNull();
  });
});

describe("lines of code", () => {
  test("without what is looked for", () => {
    for (const line of ["", "if", "while", "if (", "if ()", "ifx (a)", "// if (a) {", "for (;;) {", "} else {", "notif (a)"]) expect(condition(line, "cpp")).toBeNull();
    for (const line of ["", "return", "return;", "returned = 3", "x = 1"]) expect(returned(line, "cpp")).toBeNull();
    for (const line of ["", "x", "x == 3", "xy = 3", "a.x = 3", "x <= 3", "x != 3"]) expect(assigned(line, "x", "cpp")).toBeNull();
  });
  test("with comments, strings and other signs around", () => {
    expect(condition("if (a[(i + 1) % n] == ')' && b == \"(\") { // go", "cpp")?.code).toBe("a[(i + 1) % n] == ')' && b == \"(\"");
    expect(condition("    elif a >= b:  # note: this", "python")).toEqual({ kind: "if", code: "a >= b" });
    expect(condition("while !q.is_empty() {", "rust")).toEqual({ kind: "while", code: "!q.is_empty()" });
    expect(returned("    return a + b  # sum", "python")).toBe("a + b");
    expect(returned("  if (x) { return y; }", "cpp")).toBe("y");
    expect(returned("    return {a, b};", "cpp")).toBe("{a, b}");
    expect(assigned("x -= 2", "x", "python")).toBe("x - (2)");
  });
  test("parameters of functions that are not there, or have none", () => {
    expect(parameters("def f():\n    pass", "f", "python")).toEqual([]);
    expect(parameters("def g(a):\n    pass", "f", "python")).toEqual([]);
    expect(parameters("", "f", "cpp")).toEqual([]);
    expect(parameters("int f(void) {", "f", "c")).toEqual([]);
    expect(parameters("int f(int a[], char** b, struct T* c) {", "f", "c")).toEqual(["a", "b", "c"]);
    expect(parameters("fn f(&self, mut a: Vec<(i32, i32)>, b: &mut [i32]) {", "f", "rust")).toEqual(["a", "b"]);
    expect(parameters("func f(a, b int, c map[string]int) {", "f", "go")).toEqual(["a", "b", "c"]);
  });
});

describe("the story", () => {
  test("of nothing, one step, or steps outside the answer", () => {
    expect(tell(run("", []))).toEqual([]);
    expect(stops([], false)).toEqual([]);
    expect(texts(run("def f():\n    pass\n", [step(2, {})]))).toEqual(["Start f."]);
    expect(texts(run("def f():\n    pass\n", [step(2, {}), step(0, {}, { stack: [], returned: "None" })])).at(-1)).toBe("Finished.");
    expect(() => tell(run("", [step(0, {}, { stack: [] }), step(99, { a: "1" }), step(-1, {})]))).not.toThrow();
  });
  test("names the answer once, shortened when long", () => {
    const steps = [step(2, {}), step(0, {}, { stack: [] })];
    expect(texts(run("def f():\n    return 0\n", steps, { answer: "0" })).at(-1)).toBe("Finished. The answer is 0.");
    expect(texts(run("def f():\n    return 0\n", steps, { answer: "x".repeat(5000) })).at(-1)!.length).toBeLessThan(120);
  });
  const code = "def f(xs):\n    a = 1\n    b = 2\n";
  const change = (layout: string, before: string[], after: string[], line = code, type = "list") =>
    texts(run(line, [step(2, { xs: "?" }, { scenes: [cells("xs", layout, before, { type })] }), step(3, { xs: "?" }, { scenes: [cells("xs", layout, after, { type })] })]))[1];
  test("of what comes into a structure and leaves it", () => {
    expect(change("STACK", [], ["1"])).toBe("Put 1 on top of xs.");
    expect(change("STACK", ["1"], [])).toBe("Take 1 off the top of xs. xs is empty now.");
    expect(change("QUEUE", ["1", "2"], ["2"])).toBe("Take 1 from the front of xs.");
    expect(change("QUEUE", ["1", "1"], ["1"])).toBe("Take 1 from the front of xs.");
    expect(change("QUEUE", ["1"], ["0", "1"])).toBe("0 joins the front of xs.");
    expect(change("ARRAY", ["1", "2", "3"], ["1", "3"])).toBe("Remove 2 from xs.");
    expect(change("ARRAY", ["1", "2"], [])).toBe("xs is empty now.");
    expect(change("ARRAY", ["1", "2", "3"], ["9"])).toBe("xs changes.");
    expect(change("ARRAY", ["1", "2", "3"], ["7", "8", "9"])).toBe("xs changes in 3 places.");
    expect(change("ARRAY", ["1", "2", "3"], ["3", "2", "1"])).toBe("Swap 1 and 3.");
    expect(change("ARRAY", ["1", "2"], ["1", "2"])).toBe("");
    expect(change("ARRAY", ["1", "2"], [], "def f(xs):\n    xs = []\n    b = 2\n")).toBe("xs starts empty again.");
    expect(change("HEAP", ["1", "5", "3"], ["3", "5"])).toBe("Take 1 off the heap. 3 is on top.");
    expect(change("HEAP", [], ["4"])).toBe("Add 4 to the heap. 4 is on top.");
    expect(change("HEAP", ["4"], [])).toBe("Take 4 off the heap.");
  });
  test("of table entries whose keys hold signs", () => {
    expect(change("MAP_SET", [], ["'a: b': 1"])).toBe("Store 'a: b' → 1 in xs.");
    expect(change("MAP_SET", ["'a': 1"], ["'a': 2"])).toBe("In xs, 'a' goes from 1 to 2.");
    expect(change("MAP_SET", ["3"], [])).toBe("Remove 3 from xs.");
    expect(change("MAP_SET", [], ["(1, 2)"])).toBe("Add (1, 2) to xs.");
  });
  test("of a grid's cells and new rows", () => {
    const grid = (rows: string[][]): Scene => cells("g", "GRID", [], { rows: rows.length, cols: rows[0]?.length ?? 0, nodes: rows.flatMap((r, i) => r.map((label, c) => ({ id: `${i},${c}`, label }))) });
    const say = (a: string[][], b: string[][]) => texts(run(code, [step(2, { g: "?" }, { scenes: [grid(a)] }), step(3, { g: "?" }, { scenes: [grid(b)] })]))[1];
    expect(say([["0", "0"]], [["0", "5"]])).toBe("g[0][1] becomes 5 (it was 0).");
    expect(say([["0", "0", "0"]], [["1", "1", "1"]])).toBe("g changes in 3 places.");
    expect(say([["1", "2"]], [["1", "2"], ["3", "4"]])).toBe("Add the row 3, 4 to g.");
    expect(say([], [[]])).toBe("Add the row (empty) to g.");
  });
  test("of a list whose links change", () => {
    const list = (edges: [string, string][]): Scene => cells("head", "LINKED_LIST", [], { type: "ListNode",
      nodes: [{ id: "0x1", label: "1" }, { id: "0x2", label: "2" }], edges: edges.map(([from, to]) => ({ from, to, label: "next" })) });
    const say = (a: [string, string][], b: [string, string][]) => texts(run(code, [step(2, {}, { scenes: [list(a)] }), step(3, {}, { scenes: [list(b)] })]))[1];
    expect(say([["0x1", "0x2"]], [])).toBe("Node 1 now points to nothing.");
    expect(say([], [["0x2", "0x1"]])).toBe("Node 2 now points to node 1.");
    expect(say([["0x1", "0x2"]], [["0x1", "0x1"]])).toBe("Node 1 now points to node 1.");
  });
  test("of recursion that ends several calls at once", () => {
    const story = tell(run("def f(n):\n    return f(n - 1)\n", [step(2, { n: "2" }), step(2, { n: "1" }, { stack: ["f", "f"] }),
      step(2, { n: "0" }, { stack: ["f", "f", "f"] }), step(0, {}, { stack: [] })]));
    expect(story.map((m) => m.calls.length)).toEqual([1, 2, 3, 0]);
    expect(story[3].text).toBe("Finished.");
  });
  test("stops everywhere when nothing matters", () => {
    const quiet = tell(run(code, [step(2, {}), step(3, {}), step(3, {})]));
    expect(stops(quiet, false)).toEqual([0, 1, 2]);
  });
});

describe("changing values", () => {
  test("typed text at the edges", () => {
    expect(literal("", "3", "c")).toHaveProperty("error");
    expect(literal("--1", "3", "c")).toHaveProperty("error");
    expect(literal("1".repeat(201), "3", "python")).toHaveProperty("error");
    expect(literal("-0", "3", "c")).toEqual({ value: "-0" });
    expect(literal("2.5", "3", "python")).toEqual({ value: "2.5" });
    expect(literal("3", "2.5", "c")).toEqual({ value: "3" });
    expect(literal("maybe", "true", "cpp")).toHaveProperty("error");
    expect(literal("TRUE", "false", "cpp")).toEqual({ value: "true" });
    expect(literal("", "'a'", "cpp")).toHaveProperty("error");
    expect(literal("'", "'a'", "cpp")).toEqual({ value: "'\\''" });
    expect(literal("\\", "'a'", "cpp")).toEqual({ value: "'\\\\'" });
    expect(literal("😀", "'a'", "rust")).toEqual({ value: "'😀'" });
    expect(literal("", "'abc'", "python")).toEqual({ value: "''" });
    expect(literal("a\"b", "\"x\"", "python")).toEqual({ value: "\"a\\\"b\"" });
  });
  test("what cannot be", () => {
    for (const v of ["", "?", "[]", "0x10", "None", "'a", "<optimized out>"]) expect(canEdit(v, "python")).toBe(false);
    const xs = cells("xs", "ARRAY", ["1"], { type: "std::vector<int>" });
    expect(elementName(xs, step(1, {}), "cpp", 0, "1")).toBeNull(); // not a variable here
    expect(elementName(xs, step(0, { xs: "[1]" }), "cpp", 0, "1")).toBeNull(); // outside the answer
    expect(elementName(xs, step(1, {}, { vars: [{ name: "xs", value: "[1]", outer: true }] }), "cpp", 0, "1")).toBeNull();
  });
  test("lists of changes, empty and repeated", () => {
    expect(withEdit([], 0, "a", "1")).toEqual([{ step: 0, name: "a", value: "1" }]);
    const one: Edit = { step: 1, name: "a", value: "1", applied: true };
    expect(withoutEdit([one], one)).toEqual([]);
    expect(editsAt(run("", []), 0)).toEqual([]);
    expect(editsAt(run("", [], { first: 1, edits: [one, { ...one, applied: false }] }), 0)).toEqual([one]);
  });
  test("the step before a change to an element", () => {
    const grid = cells("g", "GRID", [], { nodes: [{ id: "0,1", label: "9" }, { id: "1,0", label: "9" }] });
    const at = step(2, { a: "9" }, { scenes: [cells("xs", "ARRAY", ["1", "9"]), grid] });
    const was = (name: string) => unedited(at, [{ step: 0, name, value: "9", applied: true, before: "0", after: "9" }]);
    expect(was("xs[1]").scenes[0].cells.map((c) => c.value)).toEqual(["1", "0"]);
    expect(was("g[1][0]").scenes[1].nodes!.map((n) => n.label)).toEqual(["9", "0"]);
    expect(was("a").vars[0].value).toBe("0");
    for (const odd of ["xs[7]", "zz", "xs[i]", ""]) expect(was(odd)).toEqual(at);
  });
});

describe("drawing", () => {
  test("cells of nothing, of one, in no space", () => {
    for (const width of [0, 1, 100000])
      for (const n of [0, 1, 300]) {
        const s = cells("xs", "ARRAY", Array(n).fill("1"), { window: [0, n - 1], compare: [0, n], pointers: [{ label: "i", at: -1 }] });
        const d = layoutCells(s, extentOf([s]), width);
        expect(d.cells.length).toBe(n);
        expect(d.pills).toEqual([]);
        expect([d.width, d.height, ...d.cells.flatMap((c) => [c.x, c.y])].every((v) => Number.isFinite(v) && v >= 0)).toBe(true);
      }
    expect(extentOf([])).toEqual({ chars: 2, pills: 0, count: 0 });
    expect(shorten("x".repeat(99)).length).toBe(16);
    expect(markCells(cells("q", "QUEUE", ["1", "1"]), undefined).every((c) => !c.changed)).toBe(true);
    expect(markCells(cells("q", "QUEUE", ["1", "1"]), cells("q", "QUEUE", ["1"])).map((c) => !!c.changed)).toEqual([false, true]);
  });
  test("linked structures without nodes, or with links to nowhere", () => {
    const scene = (nodes: Scene["nodes"], edges: Scene["edges"]) => cells("head", "LINKED_LIST", [], { nodes, edges });
    for (const layout of ["LINKED_LIST", "BINARY_TREE", "NARY_TREE", "GRAPH", "HEAP"])
      for (const s of [scene([], []), scene(undefined, undefined), scene([{ id: "0x1", label: "1" }], [{ from: "0x1", to: "0x2", label: "next" }, { from: "0x1", to: "0x1", label: "prev" }])]) {
        const steps = [step(1, {}, { scenes: [{ ...s, layout }] })];
        const d = draw(steps, 0, groups(steps), steps[0].scenes, tell(run("", steps)));
        expect(d.links.length).toBeLessThanOrEqual(1);
        expect(d.nodes.length).toBe(s.nodes?.length ?? 0);
        expect(d.links.every((l) => !/NaN|undefined/.test(l.path)) && Number.isFinite(d.width) && Number.isFinite(d.height)).toBe(true);
      }
  });
  test("a grid that grows marks only what is new", () => {
    const grid = (ids: string[]): Scene => cells("g", "GRID", [], { nodes: ids.map((id) => ({ id, label: "1" })) });
    const steps = [step(1, {}, { scenes: [grid(["0,0"])] }), step(1, {}, { scenes: [grid(["0,0", "1,0"])] })];
    expect(changedCells(steps, 1, steps[1].scenes[0]).has("0,0")).toBe(false);
  });
  test("graphs from empty and broken neighbour lists", () => {
    const code = "u = q.popleft()\nfor v in g[u]:\n    q.append(v)\n";
    const table = (values: string[]) => run(code, [step(1, { u: "0" }, { scenes: [cells("g", "MAP_SET", values)] })]);
    expect(walks(table([])).size).toBe(0);
    expect(walks(table(["0: []"])).size).toBe(0); // no links at all: a table says more
    expect(walks(table(["0: [1, ..."])).size).toBe(0);
    const r = table(["0: [1, 1, 5]", "1: []"]);
    const g = withGraphs(r, walks(r), new Set()).steps[0].scenes[0];
    expect(g.nodes!.map((n) => n.id)).toEqual(["0", "1", "5"]); // 5 has no list of its own
    expect(g.edges!.length).toBe(2);
    expect(walks(run("", [])).size).toBe(0);
  });
});

test("playback stays inside the run", () => {
  expect([clampStep(-1, 3), clampStep(3, 3), clampStep(1, 3), clampStep(0, 0)]).toEqual([0, 2, 1, 0]);
  expect(stepDuration("", 1)).toBeGreaterThan(0);
});
