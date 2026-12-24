import { expect, test } from "bun:test";
import { workOut } from "../src/expr";
import { walks, withGraphs } from "../src/graph";
import { draw, groups } from "../src/linked";
import type { Result, Scene, Step, Value } from "../src/protocol";
import { tell } from "../src/story";

const grid = (title: string, rows: number[][]): Scene => {
  const cols = Math.max(...rows.map((r) => r.length));
  return { title, type: "list", layout: "GRID", cells: [], pointers: [], rows: rows.length, cols,
    nodes: rows.flatMap((r, i) => Array.from({ length: cols }, (_, c) => ({ id: `${i},${c}`, label: r[c] === undefined ? "" : String(r[c]) }))) };
};
const queue = (title: string, values: string[]): Scene => ({ title, type: "deque", layout: "QUEUE", cells: values.map((value) => ({ label: "", value })), pointers: [] });
const step = (line: number, vars: Record<string, string>, scenes: Scene[], stack = ["f"]): Step => ({
  line, function: stack[0], scenes, watches: [], stack,
  vars: Object.entries(vars).map(([name, value]): Value => ({ name, value })),
});
const result = (code: string, steps: Step[], language = "python"): Result => ({ type: "result", function: "f", language, code, steps });

const bfs = "def f(g):\n    q = deque([0])\n    while q:\n        u = q.popleft()\n        for v in g[u]:\n            q.append(v)\n";
const rows = [[1, 2], [3], [3], []];

test("neighbour lists become a graph in every language's loop", () => {
  const steps = [step(1, {}, [grid("g", rows), queue("q", ["0"])])];
  expect(walks(result(bfs, steps)).get("g")).toEqual({ here: ["u"], next: ["v"], queue: "q", matrix: false });
  for (const [language, code] of [["cpp", "for (int v : g[u]) dfs(v);"], ["cpp", "for (const auto& v : g[u]) { seen[v] = 1; dfs(v, u); }"],
    ["rust", "while let Some(u) = q.pop_front() { for &v in &g[u as usize] { q.push_back(v); } }"], ["rust", "for v in g[u].iter() { if seen[*v] {} dfs(v); }"], ["go", "for _, v := range g[u] { dfs(v) }"]])
    expect(walks(result(code, steps, language)).get("g")?.here).toEqual(["u"]);
});

test("ordinary grids stay tables", () => {
  const flood = "def f(g, r, c):\n    if g[r][c] == 1:\n        f(g, r + 1, c)\n        f(g, r, c + 1)\n";
  expect(walks(result(flood, [step(1, {}, [grid("g", [[1, 0], [0, 1]])])])).size).toBe(0);
  const total = "for x in g[r]:\n    total += x\n";
  expect(walks(result(total, [step(1, {}, [grid("g", [[1, 0], [0, 1]])])])).size).toBe(0);
  expect(walks(result(bfs, [step(1, {}, [grid("g", [[10, 20], [30, 40]])])])).size).toBe(0); // no such nodes
});

test("values that are only collected or compared are no nodes", () => {
  for (const code of ["for i in range(n):\n    for j in range(n):\n        if m[i][j] == 1:\n            cols.append(j)\n",
    "for r in range(n):\n    for v in m[r]:\n        best = max(best, v)\n"])
    expect(walks(result(code, [step(1, {}, [grid("m", [[0, 1], [1, 1]])])])).size).toBe(0);
});

test("a 0/1 matrix connects i and j", () => {
  const code = "def dfs(i):\n    for j in range(n):\n        if m[i][j] == 1 and j not in seen:\n            dfs(j)\n";
  const r = result(code, [step(1, { i: "0" }, [grid("m", [[1, 1, 0], [1, 1, 0], [0, 0, 1]])])]);
  const scene = withGraphs(r, walks(r), new Set()).steps[0].scenes[0];
  expect(scene.layout).toBe("GRAPH");
  expect(scene.edges?.map((e) => e.from + e.to)).toEqual(["01", "10"]);
  expect(withGraphs(r, walks(r), new Set(["m"])).steps[0].scenes[0].layout).toBe("GRID");
});

test("a search shows done, here, queued and new nodes, in layers", () => {
  const g = grid("g", rows);
  const raw = result(bfs, [
    step(4, {}, [g, queue("q", ["0"])]), step(5, { u: "0" }, [g, queue("q", [])]),
    step(4, { u: "0", v: "2" }, [g, queue("q", ["1", "2"])]), step(5, { u: "1", v: "2" }, [g, queue("q", ["2"])]),
  ]);
  const r = withGraphs(raw, walks(raw), new Set()), story = tell(r);
  const at = (i: number) => draw(r.steps, i, groups(r.steps), [r.steps[i].scenes[0]], story);
  expect(at(0).nodes.map((n) => n.state)).toEqual(["waiting", "new", "new", "new"]);
  expect(at(3).nodes.map((n) => n.state)).toEqual(["done", "here", "waiting", "new"]);
  const y = at(3).nodes.map((n) => n.y);
  expect(y[1]).toBe(y[2]);
  expect(y[0] < y[1] && y[1] < y[3]).toBe(true);
  expect(at(3).pills.map((p) => p.label)).toEqual(["u"]); // v = 2 is left over: 1 leads only to 3
});

test("a long condition lists what was looked at", () => {
  const w = workOut("r < 0 or c < 0 or r == 3", new Map([["r", 1], ["c", -1]]), "python");
  expect(w?.checks).toEqual([{ code: "r < 0", text: "1 < 0", yes: false }, { code: "c < 0", text: "-1 < 0", yes: true }]);
});
