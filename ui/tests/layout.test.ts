import { expect, test } from "bun:test";
import { markCells, extentOf, inUse, layoutCells, oneLine, widthOf } from "../src/layout";
import { stepDuration } from "../src/playback";
import type { Scene } from "../src/protocol";

const scene = (n: number, more: Partial<Scene> = {}): Scene => ({
  title: "nums", type: "int[]", layout: "ARRAY", pointers: [],
  cells: Array.from({ length: n }, (_, i) => ({ label: `[${i}]`, value: String(i) })),
  ...more,
});
const lay = (s: Scene, width = 600) => layoutCells(s, extentOf([s]), width);

test("cells do not overlap and stay inside the width", () => {
  const { cells, width, height } = lay(scene(40), 400);
  for (let i = 1; i < cells.length; ++i) {
    const a = cells[i - 1], b = cells[i];
    expect(b.y > a.y || b.x >= a.x + a.w).toBe(true);
    expect(b.x + b.w).toBeLessThanOrEqual(width);
    expect(b.y).toBeLessThan(height);
  }
  expect(new Set(cells.map((c) => c.y)).size).toBeGreaterThan(1);
});

test("two pointers on one cell are stacked above it", () => {
  const { pills, cells } = lay(scene(4, { pointers: [{ label: "i", at: 2 }, { label: "j", at: 2 }, { label: "k", at: 9 }] }));
  expect(pills.map((p) => p.key)).toEqual(["i#0", "j#0"]); // k points outside
  expect(pills[0].x).toBe(cells[2].x);
  expect(pills[1].y).toBeLessThan(pills[0].y);
  expect(pills[1].y).toBeGreaterThanOrEqual(0);
});

test("a range over several rows has one piece per row; an empty range none", () => {
  const s = scene(20, { window: [1, 18] });
  const { windows, cells } = lay(s, 300);
  expect(windows.length).toBe(new Set(cells.slice(1, 19).map((c) => c.y)).size);
  expect(lay(scene(5, { window: [3, 2] })).windows).toEqual([]);
  expect(lay(scene(5, { window: [3, 99] })).windows.length).toBe(1);
});

test("compared cells are joined only in the same row", () => {
  expect(lay(scene(4, { compare: [0, 3] })).arc).not.toBeNull();
  expect(lay(scene(40, { compare: [0, 39] }), 300).arc).toBeNull();
  expect(lay(scene(4, { compare: [0, 7] })).arc).toBeNull();
});

test("long sentences stay longer; speed divides", () => {
  expect(stepDuration("Go to the left child of 3: node 9.", 1)).toBeGreaterThan(stepDuration("best is 0.", 1));
  expect(stepDuration("x", 2)).toBe(stepDuration("x", 1) / 2);
});

test("table entries are compared by key, queue items by value", () => {
  const of = (layout: string, values: string[]): Scene =>
    ({ title: "m", type: "", layout, cells: values.map((value) => ({ label: "", value, changed: true, prev: "?" })), pointers: [] });
  const table = markCells(of("MAP_SET", ["'b': 1", "'c': 1", "'e': 2"]), of("MAP_SET", ["'c': 1", "'e': 1"]));
  expect(table.map((c) => [!!c.changed, c.prev])).toEqual([[true, undefined], [false, undefined], [true, "1"]]);
  const queue = markCells(of("QUEUE", ["2", "3"]), of("QUEUE", ["1", "2"]));
  expect(queue.map((c) => !!c.changed)).toEqual([false, true]);
});

test("the room asked for fits all the cells in one row", () => {
  const s = scene(7, { pointers: [{ label: "left", at: 0 }] });
  expect(new Set(layoutCells(s, extentOf([s]), widthOf(extentOf([s]))).cells.map((c) => c.y)).size).toBe(1);
});

test("structures that the lines around a stop do not use become one line", () => {
  const of = (title: string, more: Partial<Scene> = {}) => scene(2, { title, ...more });
  const lines = ["int x = 0;", "a[0] = 1;", "x++;", "x++;", "x++;", "x++;", "b[a2] = 1;"];
  const three = [of("a"), of("b"), of("c")];
  expect([...inUse(three, lines, 2)]).toEqual(["a"]);
  expect([...inUse(three, lines, 4)]).toEqual(["b"]);
  expect([...inUse(three, [...lines.slice(0, 6), "y"], 5)]).toEqual(["a"]); // the last one used
  expect([...inUse(three, ["x"], 0)]).toEqual(["a"]);
  expect(inUse(three.slice(1), lines, 0).size).toBe(2); // two always fit
  expect(inUse([...three, of("t", { layout: "BINARY_TREE" })], lines, 2).has("t")).toBe(true);
  expect(oneLine(of("g", { rows: [["1", "2"], ["3", ""]] }))).toBe("[1, 2], [3]");
  expect(oneLine(scene(0))).toBe("empty");
});
