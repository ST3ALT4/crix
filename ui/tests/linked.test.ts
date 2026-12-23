import { expect, test } from "bun:test";
import { changedCells, draw, groups, nodesAt } from "../src/linked";
import type { Scene, Step } from "../src/protocol";
import type { Moment } from "../src/story";

type Link = [string, string, string];
const step = (layout: string, ids: string[], edges: Link[], more: Partial<Scene> = {}): Step => ({
  line: 1, function: "f", narration: "", watches: [], vars: [], stack: ["f"],
  scenes: [{
    title: "head", type: "", layout, cells: [], pointers: [],
    nodes: ids.map((id) => ({ id, label: id.slice(2) })),
    edges: edges.map(([from, to, label]) => ({ from, to, label })),
    ...more,
  }],
});
const drawAt = (steps: Step[], at: number, story: Moment[] = []) => draw(steps, at, groups(steps), steps[at].scenes, story);
const at = (d: ReturnType<typeof draw>, id: string) => d.nodes.find((n) => n.id === id)!;

test("reversing a link keeps the nodes in place and marks the link", () => {
  const steps = [
    step("LINKED_LIST", ["0x1", "0x2", "0x3"], [["0x1", "0x2", "next"], ["0x2", "0x3", "next"]]),
    step("LINKED_LIST", ["0x2", "0x1", "0x3"], [["0x2", "0x1", "next"]]),
  ];
  const a = drawAt(steps, 0), b = drawAt(steps, 1);
  for (const id of ["0x1", "0x2", "0x3"]) expect(at(b, id).x).toBe(at(a, id).x);
  expect(b.links.length).toBe(1);
  expect(b.links[0].changed).toBe(true);
  expect(b.nodes.filter((n) => n.ends).map((n) => n.id)).toEqual(["0x1", "0x3"]);
});

test("recursion into a subtree leaves the rest of the tree, faint, where it was", () => {
  const all: Link[] = [["0x1", "0x2", "left"], ["0x1", "0x3", "right"], ["0x3", "0x4", "right"]];
  const steps = [
    step("BINARY_TREE", ["0x1", "0x2", "0x3", "0x4"], all),
    step("BINARY_TREE", ["0x3", "0x4"], [["0x3", "0x4", "right"]]),
    step("BINARY_TREE", [], [], { null: true }),
  ];
  const a = drawAt(steps, 0), b = drawAt(steps, 1);
  expect(b.nodes.map((n) => [n.id, n.x, n.y])).toEqual(a.nodes.map((n) => [n.id, n.x, n.y]));
  expect(b.nodes.filter((n) => n.shown).map((n) => n.id)).toEqual(["0x3", "0x4"]);
  expect(drawAt(steps, 2).nodes.every((n) => !n.shown)).toBe(true);
  // children on their own side, even a lone one
  expect(at(a, "0x2").x).toBeLessThan(at(a, "0x1").x);
  expect(at(a, "0x4").x).toBeGreaterThan(at(a, "0x3").x);
});

test("a marker alone brings back known nodes, not unknown ones", () => {
  const loose = (id: string) => ({ id, label: id, loose: true });
  const steps = [
    step("LINKED_LIST", ["0x1", "0x2"], [["0x1", "0x2", "next"]]),
    step("LINKED_LIST", [], [["0x9", "0x2", "next"]], { nodes: [{ id: "0x1", label: "1" }, loose("0x2"), loose("0x9")] }),
  ];
  expect(drawAt(steps, 1).nodes.map((n) => [n.id, n.shown])).toEqual([["0x1", true], ["0x2", true]]);
});

test("a recursion marks each node: new, waiting, here, done with its answer", () => {
  const all: Link[] = [["0x1", "0x2", "left"], ["0x1", "0x3", "right"]];
  const steps = Array.from({ length: 4 }, () => step("BINARY_TREE", ["0x1", "0x2", "0x3"], all));
  const moment = (nodes: string[], gave?: Moment["gave"]): Moment =>
    ({ text: "", why: "", key: true, line: 1, known: new Set(), calls: nodes.map((node) => ({ name: "f", label: "f", node })), gave });
  const story = [moment(["0x1"]), moment(["0x1", "0x2"]), moment(["0x1"], { node: "0x2", value: "1" }), moment(["0x1", "0x3"])];
  const states = (i: number) => drawAt(steps, i, story).nodes.map((n) => n.state);
  expect(states(0)).toEqual(["here", "new", "new"]);
  expect(states(1)).toEqual(["waiting", "here", "new"]);
  expect(states(2)).toEqual(["here", "done", "new"]);
  expect(states(3)).toEqual(["waiting", "done", "here"]);
  const d = drawAt(steps, 3, story);
  expect(d.badges.map((b) => [b.id, b.label])).toEqual([["0x2", "1"]]);
  expect(d.links.filter((l) => l.onPath).length).toBe(1);
});

test("lists that come to share nodes are one drawing, a row for each", () => {
  const two = (a: Scene, b: Scene): Step => ({ ...step("LINKED_LIST", [], []), scenes: [a, b] });
  const s = (title: string, ids: string[], edges: Link[]) => ({ ...step("LINKED_LIST", ids, edges).scenes[0], title });
  const steps = [
    two(s("a", ["0x1", "0x3"], [["0x1", "0x3", "next"]]), s("b", ["0x2"], [])),
    two(s("a", ["0x1", "0x2"], [["0x1", "0x2", "next"]]), s("b", ["0x2"], [])),
  ];
  const d = drawAt(steps, 1);
  expect(d.nodes.map((n) => n.id).sort()).toEqual(["0x1", "0x2", "0x3"]);
  expect(at(d, "0x1").y).toBe(at(d, "0x3").y);
  expect(at(d, "0x2").y).toBeGreaterThan(at(d, "0x1").y);
});

test("nodes named by path are not carried over", () => {
  const steps = [
    step("BINARY_TREE", ["head", "head/left"], [["head", "head/left", "left"]]),
    step("BINARY_TREE", ["head"], []),
  ];
  expect(nodesAt(steps, 1, groups(steps), "BINARY_TREE/head").size).toBe(1);
});

test("nodes never overlap; cycles end", () => {
  const ids = Array.from({ length: 15 }, (_, i) => `0x${i + 1}`);
  const heap: Link[] = ids.slice(1).map((id, i) => [ids[Math.floor(i / 2)], id, i % 2 ? "right" : "left"]);
  const ring: Link[] = ids.map((id, i) => [id, ids[(i + 1) % ids.length], "next"]);
  for (const [layout, links] of [["BINARY_TREE", heap], ["HEAP", heap], ["NARY_TREE", heap], ["NARY_TREE", ring],
                                 ["GRAPH", ring], ["LINKED_LIST", ring], ["BINARY_TREE", ring]] as [string, Link[]][]) {
    const d = drawAt([step(layout, ids, links)], 0);
    expect(d.nodes.length).toBe(15);
    for (const a of d.nodes) {
      expect(a.x >= 0 && a.y >= 0 && a.x + a.w <= d.width && a.y + a.h <= d.height).toBe(true);
      for (const b of d.nodes)
        if (a !== b) expect(Math.abs(a.x - b.x) >= a.w - 0.01 || Math.abs(a.y - b.y) >= a.h - 0.01).toBe(true);
    }
  }
});

test("only the grid cells that differ are changed", () => {
  const grid = (v: string) => step("GRID", [], [], { nodes: [{ id: "0,0", label: "1", changed: true }, { id: "0,1", label: v, changed: true }] });
  const steps = [grid("1"), grid("2")];
  expect([...changedCells(steps, 1, steps[1].scenes[0])]).toEqual(["0,1"]);
  expect(changedCells(steps, 0, steps[0].scenes[0]).size).toBe(0);
});
