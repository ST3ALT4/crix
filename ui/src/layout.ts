// Where the cells of an array-like structure go. Sizes are in SVG units (px).
import type { Cell, Scene } from "./protocol";

export const CELL_H = 50;
export const PILL_H = 20;
const CHAR_W = 10;
const GAP = 0; // the cells share their borders
const INDEX_H = 20;
const ARC_H = 26;
const PAD = 8;

interface Box {
  x: number;
  y: number;
  w: number;
}

interface Pill extends Box {
  key: string;
  label: string;
}

interface CellsLayout {
  cells: Box[];
  pills: Pill[];
  windows: { x: number; y: number; w: number; h: number }[];
  arc: { path: string } | null;
  width: number;
  height: number;
}

export const shorten = (s: string, max = 16) => (s.length > max ? s.slice(0, max - 1) + "…" : s);

// Pills above one cell, at most; all of these are taken over the whole
// run, so that nothing jumps from step to step.
// The values of a table with their places, "row,column".
export const tableCells = (s: Scene) => (s.rows ?? []).flatMap((row, r) => row.map((label, c) => ({ id: `${r},${c}`, label })));

export interface Extent {
  chars: number;
  pills: number;
  count: number; // cells
}

export function extentOf(scenes: Scene[]): Extent {
  const e = { chars: 2, pills: 0, count: 0 };
  for (const s of scenes) {
    e.count = Math.max(e.count, s.cells?.length ?? 0);
    for (const c of s.cells ?? []) e.chars = Math.max(e.chars, shorten(c.value).length);
    const at = new Map<number, number>();
    for (const p of s.pointers) {
      const n = (at.get(p.at) ?? 0) + 1;
      at.set(p.at, n);
      e.pills = Math.max(e.pills, n);
      e.chars = Math.max(e.chars, shorten(p.label).length);
    }
  }
  return e;
}

// The room the cells take in one row.
export const widthOf = (e: Extent) => Math.max(e.count, 2) * (Math.max(50, e.chars * CHAR_W + 16) + GAP) - GAP + 2 * PAD;

const KINDS: Record<string, string> = {
  ARRAY: "array", GRID: "table", LINKED_LIST: "linked list", BINARY_TREE: "tree", NARY_TREE: "tree", GRAPH: "graph",
  STACK: "stack, the top is on the right", QUEUE: "queue, the front is on the left", HEAP: "heap, the top comes out first", MAP_SET: "lookup table",
};
export const kindOf = (s: Scene) =>
  s.layout === "ARRAY" && /str|char/i.test(s.type) && !/vec|list/i.test(s.type) ? "text"
    : s.layout === "MAP_SET" && s.cells?.length && !s.cells.some((c) => splitEntry(c.value)) ? "set of values" : KINDS[s.layout] ?? "";

// Structures that also make sense as one line of text.
export const FLAT = ["ARRAY", "STACK", "QUEUE", "MAP_SET", "GRID"];
export function oneLine(s: Scene): string {
  const parts = s.rows ? s.rows.map((r) => `[${r.filter((v) => v !== "").join(", ")}]`) : (s.cells ?? []).map((c) => c.value);
  return parts.slice(0, 60).join(kindOf(s) === "text" ? " " : ", ") || "empty";
}

// Which structures are drawn: those that the lines around this stop use, so that
// one does not come and go at every step. The others are shown as one line.
export function inUse(scenes: Scene[], lines: string[], at: number): Set<string> {
  if (scenes.length <= 2) return new Set(scenes.map((s) => s.title));
  const uses = (s: Scene, line: string) => new RegExp(`(?<![\\w])${s.title.replace(/[^\w.]/g, "").replace(/\./g, "\\.")}(?!\\w)`).test(line);
  const near = lines.slice(Math.max(0, at - 2), at + 3);
  const out = new Set(scenes.filter((s) => !FLAT.includes(s.layout) || s.cells?.some((c) => c.changed) || near.some((l) => uses(s, l))).map((s) => s.title));
  for (let i = at; i >= 0 && !out.size; --i) for (const s of scenes) if (uses(s, lines[i])) out.add(s.title);
  return out.size ? out : new Set([scenes[0].title]);
}

// The key and the value of a lookup table's entry; null for a set's value.
export function splitEntry(text: string): { key: string; value: string } | null {
  if (!/^[([{]/.test(text)) {
    const m = /^("(?:\\.|[^"])*"|'(?:\\.|[^'])*'|[^:]+): (.*)$/s.exec(text);
    return m && { key: m[1], value: m[2] };
  }
  // The key is a pair, a list or a struct: the ":" inside it do not count.
  const parts = /"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|[([{]|[)\]}]/g;
  for (let depth = 0, m; (m = parts.exec(text)); ) {
    if (/^[([{]/.test(m[0])) ++depth;
    else if (/^[)\]}]/.test(m[0]) && --depth === 0) {
      const end = m.index + 1;
      return text.startsWith(": ", end) ? { key: text.slice(0, end), value: text.slice(end + 2) } : null;
    }
  }
  return null;
}

// Which variables stand at which row of a table.
export const rowMarkers = (s: Scene) =>
  s.rowMarkers ?? (s.focusRow !== undefined && s.focusNames?.[0] ? [{ label: s.focusNames[0], at: s.focusRow }] : []);

// The trace compares cells by position. In a lookup table or a queue an entry
// moves when another comes or goes: there, compare by key or by value.
export function markCells(scene: Scene, before: Scene | undefined): Cell[] {
  const cells = scene.cells ?? [];
  if (scene.layout !== "MAP_SET" && scene.layout !== "QUEUE") return cells;
  const old = new Map<string, string[]>();
  for (const { value } of before?.cells ?? []) {
    const [key, entry] = scene.layout === "MAP_SET" ? [splitEntry(value)?.key ?? value, splitEntry(value)?.value ?? value] : [value, value];
    old.set(key, [...(old.get(key) ?? []), entry]);
  }
  return cells.map(({ label, value, fields }) => {
    const pair = scene.layout === "MAP_SET" ? splitEntry(value) : null;
    const was = old.get(pair?.key ?? value)?.shift();
    if (was === undefined) return { label, value, fields, changed: !!before };
    return was === (pair?.value ?? value) ? { label, value, fields } : { label, value, fields, changed: true, prev: was };
  });
}

export function layoutCells(scene: Scene, extent: Extent, width: number): CellsLayout {
  const w = Math.max(50, extent.chars * CHAR_W + 16);
  const perRow = Math.max(1, Math.floor((width - 2 * PAD + GAP) / (w + GAP)));
  const top = extent.pills * (PILL_H + 2) + 6;
  const rowH = top + CELL_H + INDEX_H + ARC_H;

  // Centred by the most cells it ever has, so that adding one moves nothing.
  const columns = Math.min(perRow, Math.max(extent.count, scene.cells?.length ?? 0));
  const left = Math.max(PAD, (width - columns * (w + GAP) + GAP) / 2);
  const cells = (scene.cells ?? []).map((_, i) => ({
    x: left + (i % perRow) * (w + GAP),
    y: Math.floor(i / perRow) * rowH + top,
    w,
  }));

  const stacked = new Map<number, number>();
  const seen = new Map<string, number>();
  const pills: Pill[] = [];
  for (const p of scene.pointers) {
    const cell = cells[p.at];
    if (!cell) continue;
    const level = stacked.get(p.at) ?? 0;
    stacked.set(p.at, level + 1);
    const twin = seen.get(p.label) ?? 0;
    seen.set(p.label, twin + 1);
    pills.push({
      key: `${p.label}#${twin}`,
      label: shorten(p.label),
      x: cell.x,
      y: cell.y - 6 - (level + 1) * (PILL_H + 2) + 2,
      w,
    });
  }

  // The [low..high] range, one piece per row it covers.
  const windows: CellsLayout["windows"] = [];
  if (scene.window) {
    const lo = Math.max(0, scene.window[0]);
    const hi = Math.min(cells.length - 1, scene.window[1]);
    for (let i = lo; i <= hi; ) {
      const last = Math.min(hi, (Math.floor(i / perRow) + 1) * perRow - 1);
      const a = cells[i], b = cells[last];
      windows.push({ x: a.x - 3, y: a.y - 3, w: b.x + b.w - a.x + 6, h: CELL_H + 6 });
      i = last + 1;
    }
  }

  let arc: CellsLayout["arc"] = null;
  if (scene.compare) {
    const a = cells[scene.compare[0]], b = cells[scene.compare[1]];
    if (a && b && a !== b && a.y === b.y) {
      const y = a.y + CELL_H + INDEX_H, x1 = a.x + w / 2, x2 = b.x + w / 2;
      arc = { path: `M${x1},${y} C${x1},${y + ARC_H - 4} ${x2},${y + ARC_H - 4} ${x2},${y}` };
    }
  }

  const rows = Math.max(1, Math.ceil(cells.length / perRow));
  return { cells, pills, windows, arc, width: Math.max(width, w + 2 * PAD), height: rows * rowH };
}
