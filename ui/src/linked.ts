// Lists, trees, heaps and graphs: which nodes and links to draw at a step, and where.
import type { Scene, Step } from "./protocol";
import type { Moment } from "./story";
import { PILL_H, shorten } from "./layout";

const NODE_H = 46;
const CHAR_W = 10;
const PAD = 16;
const BADGE_H = 20;

// How far the recursion is with a tree node.
export type State = "" | "new" | "waiting" | "here" | "done";

interface Node {
  label: string;
  links: { to: string; label: string }[];
  pointers: string[];
  row: string; // lists: the variable it was first seen in
  shown: boolean; // reachable at this step; the others are drawn faint, where they were
  changed: boolean;
  relinked: boolean;
}

export interface Drawing {
  round: boolean;
  nodes: { id: string; x: number; y: number; w: number; h: number; label: string; full: string; shown: boolean; changed: boolean; ends: boolean; state: State }[];
  links: { key: string; path: string; shown: boolean; changed: boolean; arrow: boolean; onPath: boolean }[];
  pills: { key: string; label: string; x: number; y: number; w: number; here: boolean }[];
  badges: { id: string; label: string; x: number; y: number; w: number; h: number }[];
  states: boolean; // whether the nodes show how far the recursion is
  width: number;
  height: number;
}

export const LINKED = ["LINKED_LIST", "BINARY_TREE", "NARY_TREE", "GRAPH", "HEAP"];

// Nodes with an address keep their identity from step to step, and so does a
// node that is a variable itself (a dummy head). Others are named by the path
// or index that leads to them, which means another node next time.
const hasIdentity = (s: Scene) =>
  s.layout !== "HEAP" && s.layout !== "GRAPH" && (s.nodes ?? []).every((n) => n.id.startsWith("0x") || (n.id === s.title && s.type !== "" && !s.type.includes("*") && s.layout === "LINKED_LIST"));

// Variables that share nodes belong in one drawing: list1, list2 and the merged
// list. Gives each such variable the name of its drawing.
export function groups(steps: Step[]): Map<string, string> {
  const parent = new Map<string, string>();
  const root = (t: string): string => {
    while (parent.get(t) !== t) t = parent.get(t)!;
    return t;
  };
  const owner = new Map<string, string>();
  for (const step of steps)
    for (const s of step.scenes) {
      if (!LINKED.includes(s.layout)) continue;
      const t = `${s.layout}/${s.title}`;
      if (!parent.has(t)) parent.set(t, t);
      if (!hasIdentity(s)) continue;
      for (const n of s.nodes ?? []) {
        if (n.loose) continue;
        const other = owner.get(`${s.layout}/${n.id}`);
        if (other === undefined) owner.set(`${s.layout}/${n.id}`, t);
        else if (root(other) !== root(t)) parent.set(root(t), root(other));
      }
    }
  return new Map([...parent.keys()].map((t) => [t, root(t)]));
}
export const groupOf = (all: Map<string, string>, s: Scene) => all.get(`${s.layout}/${s.title}`) ?? `${s.layout}/${s.title}`;

// The structures at step `at`: their nodes as of then, and those seen earlier
// that nothing reaches at this step (a parent during recursion).
export function nodesAt(steps: Step[], at: number, all: Map<string, string>, group: string): Map<string, Node> {
  const find = (i: number) => steps[i]?.scenes.filter((s) => LINKED.includes(s.layout) && groupOf(all, s) === group) ?? [];
  const nodes = new Map<string, Node>();
  const start = find(at).every(hasIdentity) ? 0 : at;
  for (let i = start; i <= at; ++i) {
    const scenes = find(i);
    if (!scenes.length || (i < at && !scenes.every(hasIdentity))) continue;
    for (const n of nodes.values()) {
      n.shown = n.changed = n.relinked = false;
      n.pointers = [];
    }
    const seen = new Set<string>();
    for (const scene of scenes) {
      const links = new Map<string, Node["links"]>();
      for (const e of scene.edges ?? []) {
        const list = links.get(e.from);
        if (list) list.push({ to: e.to, label: e.label });
        else links.set(e.from, [{ to: e.to, label: e.label }]);
      }
      for (const n of scene.nodes ?? []) {
        // What only a marker reaches is drawn once it has been part of the
        // structure: a pointer not yet set leads to garbage.
        const old = nodes.get(n.id);
        if (n.loose && !old) continue;
        if (seen.has(n.id)) {
          for (const p of n.pointers ?? []) if (!old!.pointers.includes(p)) old!.pointers.push(p);
          continue;
        }
        seen.add(n.id);
        const next = links.get(n.id) ?? [];
        nodes.set(n.id, {
          label: n.label,
          links: next,
          pointers: [...(n.pointers ?? [])],
          row: old?.row ?? scene.title,
          shown: true,
          changed: !!n.changed || (!!old && old.label !== n.label),
          relinked: !!old && JSON.stringify(old.links) !== JSON.stringify(next),
        });
      }
    }
  }
  return nodes;
}

type Points = Map<string, { x: number; y: number }>;

// Nodes keep the place they were first seen at, so a reversal turns the arrows
// around. Each variable that brought nodes of its own has a row.
function placeList(nodes: Map<string, Node>, w: number, rowH: number): Points {
  // A dummy head is a variable, not an address: its row comes first, above what it points to.
  const rows = new Map([...nodes].filter(([id]) => !id.startsWith("0x")).map(([, n], i) => [n.row, i]));
  const count: number[] = [];
  const at: Points = new Map();
  for (const [id, n] of nodes) {
    if (!rows.has(n.row)) rows.set(n.row, rows.size);
    const r = rows.get(n.row)!;
    const k = (count[r] = (count[r] ?? 0) + 1) - 1;
    at.set(id, { x: k * (w + 38) + (r % 2) * ((w + 38) / 2), y: r * rowH }); // shifted, so that links between rows cross no node
  }
  return at;
}

// Every subtree has its own columns; a lone left or right child stays on its side.
function placeTree(nodes: Map<string, Node>, binary: boolean, w: number): Points {
  const at: Points = new Map();
  const isChild = new Set([...nodes.values()].flatMap((n) => n.links.map((l) => l.to)));
  let column = 0;
  const visit = (id: string, depth: number) => {
    const n = nodes.get(id);
    if (!n || at.has(id)) return;
    const point = { x: 0, y: depth * 80 };
    at.set(id, point); // before the children: a cycle ends here
    if (binary) {
      const child = (side: string) => n.links.find((l) => l.label === side)?.to ?? "";
      visit(child("left"), depth + 1);
      point.x = column++;
      visit(child("right"), depth + 1);
    } else {
      const fresh = n.links.map((l) => l.to).filter((to) => nodes.has(to) && !at.has(to));
      for (const to of fresh) visit(to, depth + 1);
      if (fresh.length) point.x = (at.get(fresh[0])!.x + at.get(fresh[fresh.length - 1])!.x) / 2;
      else point.x = column++;
    }
  };
  for (const id of nodes.keys()) if (!isChild.has(id)) visit(id, 0);
  for (const id of nodes.keys()) visit(id, 0); // only cycles are left
  const gap = w + (binary ? 16 : 22);
  for (const p of at.values()) p.x *= gap;
  return at;
}

function placeCircle(nodes: Map<string, Node>, w: number): Points {
  const n = nodes.size;
  const r = n < 2 ? 0 : Math.max(80, ((w + 34) * n) / (2 * Math.PI));
  return new Map([...nodes.keys()].map((id, i) => {
    const a = (2 * Math.PI * i) / n - Math.PI / 2;
    return [id, { x: r + r * Math.cos(a), y: r + r * Math.sin(a) }];
  }));
}

// Where the recursion stands with each node, and what each finished call gave.
export function progress(story: Moment[], at: number): { states: Map<string, State>; gave: Map<string, string> } {
  const states = new Map<string, State>();
  const gave = new Map<string, string>();
  for (let i = 0; i <= at && i < story.length; ++i) {
    for (const c of story[i].calls) if (c.node) { states.set(c.node, "waiting"); gave.delete(c.node); }
    const g = story[i].gave;
    if (g) {
      states.set(g.node, "done");
      if (g.value !== null) gave.set(g.node, g.value);
    }
  }
  const calls = story[at]?.calls ?? [];
  const here = [...calls].reverse().find((c) => c.node)?.node;
  if (here) states.set(here, "here");
  return { states, gave };
}

export function draw(steps: Step[], at: number, all: Map<string, string>, scenes: Scene[], story: Moment[] = []): Drawing {
  const scene = scenes[0];
  const group = groupOf(all, scene);
  const nodes = nodesAt(steps, at, all, group);
  const list = scene.layout === "LINKED_LIST";
  const graph = scene.layout === "GRAPH";
  const tree = scene.layout === "BINARY_TREE" || scene.layout === "NARY_TREE";
  // States make sense where a function calls itself on the nodes.
  const recursive = tree && story.some((m) => m.calls.filter((c) => c.node).length > 1);
  const { states, gave } = recursive ? progress(story, at) : { states: new Map<string, State>(), gave: new Map<string, string>() };
  const path = recursive ? (story[at]?.calls ?? []).map((c) => c.node).filter((n): n is string => !!n) : [];
  const steppedOn = new Set(path.slice(1).map((n, i) => `${path[i]}>${n}`));

  const chars = Math.max(1, ...[...nodes.values()].map((n) => shorten(n.label, 12).length));
  const w = Math.max(NODE_H, chars * CHAR_W + 16);
  const h = NODE_H;

  // Room for the most pills any node has in the whole run, so that nothing moves up and down.
  let pillRows = recursive ? 1 : 0;
  if (!recursive)
    for (const s of steps) {
      const on = new Map<string, Set<string>>();
      for (const other of s.scenes)
        if (LINKED.includes(other.layout) && groupOf(all, other) === group)
          for (const n of other.nodes ?? []) {
            const names = on.get(n.id) ?? new Set();
            for (const p of n.pointers ?? []) names.add(p);
            on.set(n.id, names);
          }
      for (const names of on.values()) pillRows = Math.max(pillRows, names.size);
    }
  const pillSpace = pillRows * (PILL_H + 2);

  const place = list ? placeList(nodes, w, h + pillSpace + 64)
    : graph ? placeCircle(nodes, w)
    : placeTree(nodes, scene.layout !== "NARY_TREE", w);
  for (const p of place.values()) {
    p.x += PAD;
    p.y += PAD + pillSpace;
  }

  const order = new Map([...nodes.keys()].map((id, i) => [id, i]));
  const pairs = new Set([...nodes].flatMap(([id, n]) => n.links.map((l) => `${id}>${l.to}`)));
  let bottom = Math.max(h, ...[...place.values()].map((p) => p.y + h));
  const links: Drawing["links"] = [];
  for (const [id, n] of nodes) {
    n.links.forEach((l, k) => {
      const a = place.get(id)!, b = place.get(l.to);
      if (!b) return;
      const both = l.to !== id && pairs.has(`${l.to}>${id}`);
      if (graph && both && order.get(l.to)! < order.get(id)!) return; // one line for the two directions
      const ax = a.x + w / 2, ay = a.y + h / 2, bx = b.x + w / 2, by = b.y + h / 2;
      let path: string;
      const hop = Math.round((b.x - a.x) / (w + 38));
      if (list && a.y === b.y) {
        if (Math.abs(hop) === 1 && !(both && hop < 0)) {
          const x1 = hop > 0 ? a.x + w : a.x, x2 = hop > 0 ? b.x - 3 : b.x + w + 3;
          path = `M${x1},${ay} C${(x1 + x2) / 2},${ay} ${(x1 + x2) / 2},${by} ${x2},${by}`;
        } else { // under the nodes, deeper the further it goes
          const deep = a.y + h + 14 + Math.min(36, 9 * Math.abs(hop));
          const x1 = ax + 6, x2 = hop === 0 ? ax - 8 : bx - 6;
          path = `M${x1},${a.y + h} C${x1},${deep} ${x2},${deep} ${x2},${b.y + h + 3}`;
          bottom = Math.max(bottom, deep);
        }
      } else if (l.to === id) {
        path = `M${ax + 8},${a.y} C${ax + 30},${a.y - 28} ${ax - 30},${a.y - 28} ${ax - 8},${a.y - 2}`;
      } else {
        const len = Math.hypot(bx - ax, by - ay) || 1;
        const ux = (bx - ax) / len, uy = (by - ay) / len;
        // Where the line leaves the node: a circle, or longer than high.
        const edge = w === h && !list ? h / 2 : Math.min(w / 2 / Math.max(Math.abs(ux), 1e-6), h / 2 / Math.max(Math.abs(uy), 1e-6));
        const x1 = ax + ux * edge, y1 = ay + uy * edge, x2 = bx - ux * (edge + 3), y2 = by - uy * (edge + 3);
        path = `M${x1},${y1} C${(x1 + x2) / 2},${(y1 + y2) / 2} ${(x1 + x2) / 2},${(y1 + y2) / 2} ${x2},${y2}`;
      }
      links.push({
        key: `${id}/${l.label || l.to}/${graph ? k : ""}`,
        path,
        shown: recursive || (n.shown && nodes.get(l.to)!.shown),
        changed: n.relinked,
        arrow: list || (graph && !both),
        onPath: steppedOn.has(`${id}>${l.to}`),
      });
    });
  }

  const pills: Drawing["pills"] = [];
  const badges: Drawing["badges"] = [];
  const twins = new Map<string, number>();
  for (const [id, n] of nodes) {
    const p = place.get(id)!;
    // In a recursion every call has a "root" of its own: one "here" says it better.
    const names = recursive ? (states.get(id) === "here" ? ["here"] : []) : n.pointers;
    names.forEach((label, level) => {
      const twin = twins.get(label) ?? 0;
      twins.set(label, twin + 1);
      const pw = Math.max(30, shorten(label, 12).length * 8 + 12);
      pills.push({ key: `${label}#${twin}`, label: shorten(label, 12), x: p.x + (w - pw) / 2, y: p.y - 5 - (level + 1) * (PILL_H + 2) + 2, w: pw, here: recursive });
    });
    const answer = gave.get(id);
    if (answer !== undefined && states.get(id) === "done") {
      const bw = Math.max(BADGE_H, answer.length * 8 + 10);
      badges.push({ id, label: answer, x: p.x + w - 12, y: p.y - 6, w: bw, h: BADGE_H });
    }
  }

  const right = Math.max(0, ...[...place.values()].map((p) => p.x + w), ...pills.map((p) => p.x + p.w), ...badges.map((b) => b.x + b.w));
  const left = Math.min(0, ...pills.map((p) => p.x - 2)); // a long name on the first node
  if (left < 0) for (const p of pills) p.x = Math.max(2, p.x);
  return {
    round: !list,
    states: recursive,
    nodes: [...nodes].map(([id, n]) => ({
      id, ...place.get(id)!, w, h,
      label: shorten(n.label, 12), full: n.label, shown: recursive || n.shown, changed: n.changed,
      ends: list && n.shown && n.links.length === 0,
      state: recursive ? states.get(id) ?? "new" : "",
    })),
    links, pills, badges,
    width: right + PAD,
    height: bottom + (list ? 24 : PAD),
  };
}

// A grid write is reported for its whole row: the cells that really differ from the step before.
export function changedCells(steps: Step[], at: number, scene: Scene): Set<string> {
  const before = steps[at - 1]?.scenes.find((s) => s.title === scene.title && s.layout === scene.layout);
  const old = new Map(before?.nodes?.map((n) => [n.id, n.label]));
  return new Set((scene.nodes ?? []).filter((n) => old.has(n.id) && old.get(n.id) !== n.label).map((n) => n.id));
}
