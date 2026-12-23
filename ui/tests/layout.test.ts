import { expect, test } from "bun:test";
import { extentOf, layoutCells } from "../src/layout";
import { stepDuration } from "../src/playback";
import type { Scene, Step } from "../src/protocol";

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

test("writes play slower than steps that change nothing", () => {
  const step = (more: Partial<Step>): Step => ({
    line: 1, function: "f", narration: "", scenes: [], watches: [], vars: [], stack: ["f"], ...more,
  });
  const quiet = step({});
  const write = step({ scenes: [scene(1, { cells: [{ label: "[0]", value: "1", changed: true }] })] });
  const steps = [quiet, write];
  expect(stepDuration(steps, 1, 1)).toBeGreaterThan(stepDuration(steps, 0, 1));
  expect(stepDuration(steps, 1, 2)).toBe(stepDuration(steps, 1, 1) / 2);
});
