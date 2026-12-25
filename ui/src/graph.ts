// Neighbour lists ("graph[u] = the nodes u leads to") and 0/1 matrices, drawn as
// a graph when the code walks through them from node to node.
import { tableCells } from "./layout";
import { parseValue, type Value } from "./expr";
import type { Result, Scene, Step } from "./protocol";

// How the code walks through one structure.
export interface Walk {
  here: string[]; // variables that hold the current node, u in graph[u]
  next: string[]; // and the neighbour being looked at
  queue: string; // the queue or stack the current node is taken from, ""
  matrix: boolean;
}

// What stands before "(" without being a function of the answer.
const LANGUAGE = /^(if|elif|for|while|switch|return|and|or|not|in|range|len|max|min|abs|int|float|str|bool|ord|chr|sum|print|println|printf|sorted|set|list|tuple|dict|Some|Ok|append|swap|to_string|make_pair|pair)$/;

// Whether the code goes on to node `v`: hands it to one of its own functions, or
// puts it where the current nodes `here` come from. Otherwise it is only a value.
function goesTo(code: string, v: string, here: string[]): boolean {
  const from = new Set<string>();
  for (const u of here)
    for (const source of [`\\b${u}\\b[^=\\n]*=[^\\n=]*?(\\w+)\\s*(?:(?:\\.|->)\\s*(?:front|top|back|pop\\w*|Pop\\w*)\\s*\\(|\\[\\s*(?:0|-1|len))`, `\\b${u}\\s+in\\s+(\\w+)`, `\\b${u}\\s*:\\s*(\\w+)\\s*\\)`, `\\b${u}\\s*:=\\s*range\\s+(\\w+)`])
      for (const m of code.matchAll(new RegExp(source, "g"))) from.add(m[1]);
  for (const s of [...from]) // "level = next_level"
    for (const m of code.matchAll(new RegExp(`\\b${s}\\s*=\\s*(?:std::move\\(\\s*)?(\\w+)\\)?\\s*;?\\s*$|\\bswap\\(\\s*${s}\\s*,\\s*(\\w+)`, "gm"))) from.add(m[1] ?? m[2]);
  for (const m of code.matchAll(/(?:(\w+)\s*(?:\.|->)\s*)?(\w+)\s*[({]((?:[^(){}]|\([^()]*\))*)[)}]/g)) {
    if (!m[3].split(/[,(){}]/).some((a) => a.trim().replace(/^&/, "").replace(/ as \w+$/, "") === v)) continue;
    if (m[1] && from.has(m[1]) && /append|push|add|insert|emplace|offer|put/i.test(m[2])) return true;
    if (m[2] === "append" && from.has(m[3].split(",")[0].trim())) return true; // Go
    if (!m[1] || /^(self|this)$/.test(m[1])) if (!LANGUAGE.test(m[2])) return true;
  }
  return false;
}

function walkOf(code: string, title: string, queues: string[]): Walk | null {
  const t = title.replace(/[^\w]/g, "\\$&");
  const here = new Set<string>(), next = new Set<string>();
  let matrix = false;
  const row = `&?\\b${t}\\s*(?:\\[\\s*(\\w+)(?:\\s+as\\s+usize)?\\s*\\]|\\.get\\(\\s*&?(\\w+)[^)]*\\))(?:\\.iter\\(\\)|\\.clone\\(\\))?\\s*[:){]`;
  for (const loop of [`for\\s+&?(\\w+)\\s+in\\s+${row}`, `for\\s*\\([^:;()]*?(\\w+)\\s*:\\s*${row}`, `for\\s+\\w+\\s*,\\s*(\\w+)\\s*:=\\s*range\\s+${row}`])
    for (const m of code.matchAll(new RegExp(loop, "g"))) {
      const v = m[1];
      if (!goesTo(code, v, [m[2] ?? m[3]])) continue;
      here.add(m[2] ?? m[3]);
      next.add(v);
    }
  if (!here.size) {
    // graph[i][j] says whether i and j are connected; then j alone is passed on.
    if (new RegExp(`\\b${t}\\s*\\[[^\\]]*\\]\\s*\\[[^\\]]*\\]\\s*=[^=]`).test(code)) return null;
    for (const m of code.matchAll(new RegExp(`\\b${t}\\s*\\[\\s*(\\w+)\\s*\\]\\s*\\[\\s*(\\w+)\\s*\\]`, "g"))) {
      if (m[1] === m[2] || !goesTo(code, m[2], [m[1]])) continue;
      here.add(m[1]);
      next.add(m[2]);
      matrix = true;
    }
  }
  if (!here.size) return null;
  const queue = queues.find((q) => [...here].some((u) =>
    new RegExp(`\\b${u}\\b[^=\\n]*=[^\\n]*\\b${q}\\s*(?:(?:\\.|->)\\s*(?:front|top|back|pop\\w*|Pop\\w*)\\s*\\(|\\[\\s*(?:0|-1|len))`).test(code))) ?? "";
  return { here: [...here], next: [...next], queue, matrix };
}

// The neighbours of each node; null if the values cannot be that.
function neighbours(scene: Scene, walk: Walk): Map<string, string[]> | null {
  const out = new Map<string, string[]>();
  if (scene.layout === "MAP_SET") {
    for (const c of scene.cells ?? []) {
      const m = /^("(?:\\.|[^"])*"|'(?:\\.|[^'])*'|[^:]+): (.*)$/s.exec(c.value);
      const list = m ? parseValue(m[2]) : undefined;
      if (!m || !Array.isArray(list) || list.some((v) => typeof v !== "number" && typeof v !== "string")) return null;
      out.set(m[1].replace(/^(["'])(.*)\1$/s, "$2"), list.map(String));
    }
    return out;
  }
  if (scene.layout !== "GRID") return null;
  const rows = scene.rows?.length ?? 0;
  for (let r = 0; r < rows; ++r) out.set(String(r), []);
  for (const n of tableCells(scene)) {
    if (n.label === "") continue; // shorter row
    const [r, c] = n.id.split(",");
    const v = Number(n.label);
    if (!Number.isInteger(v) || v < 0 || v >= Math.max(rows, walk.matrix ? 2 : 0)) return null;
    if (walk.matrix) {
      if (scene.rows![0].length !== rows) return null;
      if (v === 1 && r !== c) out.get(r)!.push(c);
    } else out.get(r)?.push(String(v));
  }
  return out;
}

// The structures that can be drawn as a graph. The model's own graphs are among
// them: they get the same markers.
export function walks(result: Result): Map<string, Walk> {
  const out = new Map<string, Walk>();
  const scenes = new Map<string, Scene[]>();
  const queues = new Set<string>();
  for (const step of result.steps)
    for (const s of step.scenes) {
      if (["QUEUE", "STACK", "ARRAY"].includes(s.layout)) queues.add(s.title);
      if (!["GRID", "MAP_SET", "GRAPH"].includes(s.layout)) continue;
      const list = scenes.get(s.title);
      if (list) list.push(s);
      else scenes.set(s.title, [s]);
    }
  for (const [title, list] of scenes) {
    const walk = walkOf(result.code, title, [...queues]);
    if (!walk) continue;
    const found = list.map((s) => (s.layout === "GRAPH" ? null : neighbours(s, walk)));
    if (list.every((s, i) => s.layout === "GRAPH" || found[i]) && list.some((s, i) => s.edges?.length || [...(found[i]?.values() ?? [])].some((v) => v.length))) out.set(title, walk);
  }
  return out;
}

function asGraph(scene: Scene, step: Step, walk: Walk): Scene {
  let edges = scene.edges ?? [], nodes = scene.nodes ?? [];
  if (scene.layout !== "GRAPH") {
    const lists = neighbours(scene, walk)!;
    edges = [...lists].flatMap(([from, to]) => [...new Set(to)].map((id) => ({ from, to: id, label: "" })));
    nodes = [...new Set([...lists.keys(), ...edges.map((e) => e.to)])].map((id) => ({ id, label: id }));
  }
  const own = new Map<string, Value | undefined>(step.vars.filter((v) => !v.outer).map((v) => [v.name, parseValue(v.value)]));
  const on = new Map<string, string[]>();
  const mark = (name: string, id: string) => on.set(id, [...(on.get(id) ?? []), name]);
  const at = walk.here.filter((u) => own.has(u)).map((u) => [u, String(own.get(u))]);
  for (const [u, id] of at) mark(u, id);
  for (const v of walk.next) {
    const id = String(own.get(v));
    // Only while it is a neighbour of the current node: later it is left over.
    if (own.has(v) && !walk.here.includes(v) && at.some(([, from]) => edges.some((e) => e.from === from && e.to === id))) mark(v, id);
  }
  return {
    ...scene, layout: "GRAPH", edges, walk,
    nodes: nodes.map((n) => ({ ...n, // The walk's own variables are placed here, not where the engine saw their number.
      pointers: [...new Set([...(n.pointers ?? []).filter((p) => !walk.here.includes(p) && !walk.next.includes(p)), ...(on.get(n.id) ?? [])])] })),
  };
}

// The same run, with graphs for the structures in `found` that the reader does not want as a table.
export function withGraphs(result: Result, found: Map<string, Walk>, tables: Set<string>): Result {
  if (!found.size) return result;
  const drawn = (s: Scene) => found.has(s.title) && (s.layout === "GRAPH" || !tables.has(s.title));
  return { ...result, steps: result.steps.map((step) => ({ ...step, scenes: step.scenes.map((s) => (drawn(s) ? asGraph(s, step, found.get(s.title)!) : s)) })) };
}
