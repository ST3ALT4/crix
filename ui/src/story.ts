// Turns a trace into sentences: what each step did, why, and whether a reader
// needs to see it. Steps show the state before their line runs, so what
// happened at step i is the work of step i-1's line.
import { assigned, condition, type Check, isTrue, parameters, parseValue, returned, show, wentIn, workOut, type Value } from "./expr";
import { codeReader, itemsOf, listed, type Callback } from "./callbacks";
import { editsAt, unedited } from "./edit";
import { rowMarkers, splitEntry, tableCells } from "./layout";
import type { Cell, Result, Scene, Step, Value as Variable } from "./protocol";

export interface Moment {
  text: string;
  why: string; // the calculation behind it, "" if there is none
  checks?: Check[]; // the parts of a long condition
  key: boolean;
  line: number; // the line that did it
  calls: Call[]; // under way, outermost first
  known: Set<string>; // variables of the running function that have been set
  left?: string; // a call on this graph node just ended
  gave?: { node: string; value: string | null }; // a call on this node just ended; null = value not known
}
interface Call {
  name: string;
  label: string; // with its short arguments, "dfs(u = 3)"
  node: string | null; // the tree or list node it works on
  vertex?: string; // the graph node
  cell?: string; // the grid cell, "row,col"
}

interface Frame extends Call {
  step: Step; // its latest
  answers: Value[]; // from the calls it made, in order
  quiet: boolean; // it only handles an empty subtree
  side: string;
  returnLine: number;
  known: Set<string>; // its variables that have been set
  acted: boolean; // it changed something
  back: number; // the line it is still on after a call, 0 if none: its condition was tested before
  looped: Set<number>; // "while" lines whose body has run
  callback?: Callback; // library code calls it
  entry: number; // the line it began on
  aside: boolean; // a callback, or at work for one that orders values: no key steps
  since?: number; // the step before a line that is not done yet: it calls back, or sorts
}

const LINKED_NODES = ["LINKED_LIST", "BINARY_TREE", "NARY_TREE"];
const isTree = (layout: string) => layout === "BINARY_TREE" || layout === "NARY_TREE";
const short = (s: string, max = 40) => (s.length > max ? s.slice(0, max - 1) + "…" : s);
const plain = (s: string) => s.replace(/\b0x0+\b/g, "null").replace(/\bNone\b|\bnullptr\b/g, "null");
const join = (parts: string[]) => (parts.length < 2 ? parts.join("") : `${parts.slice(0, -1).join(", ")} and ${parts[parts.length - 1]}`);
const has = (line: string, name: string) => new RegExp(`(^|[^\\w])${name}([^\\w]|$)`).test(line);

// The variables, with the plain fields of this / self as variables of their own.
export function withMembers(vars: Variable[]): Variable[] {
  const out = vars.filter((v) => v.name !== "this" && v.name !== "self");
  const self = vars.find((v) => v.name === "this" || v.name === "self");
  const fields = self && parseValue(self.value);
  if (!fields || typeof fields !== "object" || Array.isArray(fields)) return out;
  for (const [field, value] of Object.entries(fields)) {
    const name = self.name === "self" ? `self.${field}` : field;
    if (value !== null && typeof value !== "object" && !out.some((v) => v.name === name)) out.push({ name, value: show(value), member: true });
  }
  return out;
}

// What the variables hold, as far as it is understood; the fields of this / self by their names.
export function valuesOf(step: Step): Map<string, Value> {
  const out = new Map<string, Value>();
  for (const v of step.vars) {
    if (out.has(v.name)) continue;
    const known = parseValue(v.value);
    if (known !== undefined) out.set(v.name, known);
  }
  for (const v of withMembers(step.vars)) {
    const name = v.name.replace("self.", ""), known = parseValue(v.value);
    if (v.member && !out.has(name) && known !== undefined) out.set(name, known);
  }
  return out;
}
export const typesOf = (step: Step) => new Map(step.vars.map((v) => [v.name, v.type ?? ""]));

// The element whose removal turns the longer list into the shorter; -1 if there is
// no single one. Of equal neighbours, the one at the end the code works on.
function extra(long: string[], less: string[], atFront: boolean): number {
  if (long.length !== less.length + 1) return -1;
  const front = less.every((v, k) => v === long[k + 1]), back = less.every((v, k) => v === long[k]);
  if (front || back) return front && (atFront || !back) ? 0 : less.length;
  let i = 0;
  while (i < less.length && long[i] === less[i]) ++i;
  return long.slice(i + 1).every((v, k) => v === less[i + k]) ? i : -1;
}
// The same for a heap, whose order changes: the value one of them has more.
function extraValue(long: string[], less: string[]): string | null {
  if (long.length !== less.length + 1) return null;
  const left = [...long];
  for (const v of less) {
    const at = left.indexOf(v);
    if (at < 0) return null;
    left.splice(at, 1);
  }
  return left[0];
}

const entry = (cell: Cell) => splitEntry(cell.value) ?? { key: cell.value, value: "" };

export function tell(result: Result): Moment[] {
  const { steps, language } = result;
  const lines = result.code.split("\n");
  const at = (n: number) => lines[n - 1] ?? "";
  const code = codeReader(result.code, language);
  const lambda = /(\w+)\s*=\s*\[[^\]]*\]\s*\(/.exec(result.code)?.[1];
  const functionName = (s: string) => (s === "operator()" ? lambda ?? "the helper" : s.replace(/::\{closure.*$/, ""));
  // Of several lambdas, the line tells which one runs.
  const running = (step: Step) => (step.stack[0] === "operator()" && step.line ? code.lambdaAt(step.line)?.name ?? "the helper" : functionName(step.stack[0]));
  const params = new Map<string, string[]>();
  const paramsOf = (name: string) => {
    if (!params.has(name)) params.set(name, parameters(result.code, name, language));
    return params.get(name)!;
  };
  // Names of nodes, over the whole run.
  const nodeName = new Map<string, string>();
  const nodeText = (id: string) => nodeName.get(id) ?? "another node";

  const values = valuesOf, types = typesOf;
  const own = (step: Step) => withMembers(step.vars).filter((v) => !v.outer);
  const members = new Set<string>(); // that have been set
  const pointsAt = (step: Step, name: string): { node: string; scene: Scene } | null => {
    for (const scene of step.scenes)
      if (LINKED_NODES.includes(scene.layout))
        for (const n of scene.nodes ?? []) if (n.pointers?.includes(name)) return { node: n.id, scene };
    return null;
  };
  const vertexAt = (step: Step, name: string) => {
    for (const scene of step.scenes)
      if (scene.layout === "GRAPH") for (const n of scene.nodes ?? []) if (n.pointers?.includes(name)) return { id: n.id, label: n.label, next: !scene.walk?.here.includes(name) };
    return null;
  };
  const linkedParam = (step: Step, name: string) => {
    const outer = new Set(step.vars.filter((v) => v.outer).map((v) => v.name));
    const mine = step.scenes.filter((s) => LINKED_NODES.includes(s.layout) && !outer.has(s.title));
    return mine.find((s) => paramsOf(name).includes(s.title)) ?? null;
  };
  const links = (scene: Scene, id: string) => (scene.edges ?? []).filter((e) => e.from === id);

  function call(step: Step, name: string, parent?: Frame): { frame: Frame; text: string; key: boolean } {
    const frame: Frame = { name, node: null, step, answers: [], quiet: false, side: "", returnLine: 0, known: new Set(paramsOf(name)), label: name, acted: false, back: 0, looped: new Set(), entry: step.line, aside: parent?.aside === true && (!parent.callback || parent.callback.orders) };
    const scene = linkedParam(step, name);
    const grid = step.scenes.find((s) => s.layout === "GRID" && s.focusNames?.length === 2 && s.focusNames.every((n) => paramsOf(name).includes(n)));
    if (grid) frame.cell = `${grid.focusRow},${grid.focusCol}`;
    const order = paramsOf(name);
    const args = own(step).sort((a, b) => order.indexOf(a.name) - order.indexOf(b.name)).filter((v) => order.includes(v.name) && !step.scenes.some((s) => s.title === v.name) && v.value.length <= 24 && !/size$|len$/i.test(v.name))
      .map((v) => `${v.name} = ${plain(v.value)}`);
    if (args.length) frame.label = `${name}(${args.join(", ")})`;
    const withArgs = args.length ? ` with ${join(args)}` : "";

    const vertex = scene ? undefined : order.find((p) => own(step).some((v) => v.name === p) && vertexAt(step, p));
    if (vertex) {
      const to = vertexAt(step, vertex)!;
      frame.vertex = to.id;
      const others = args.filter((a) => !a.startsWith(`${vertex} = `));
      const more = others.length ? `, with ${join(others)}` : "";
      const text = parent?.vertex !== undefined && parent.vertex !== to.id ? `Go from node ${parent.vertex} to node ${to.label}${more}.` : `Start ${parent ? name + " " : ""}at node ${to.label}${more}.`;
      return { frame, text, key: true };
    }
    if (!scene) {
      const what = parent ? `Call ${name}${withArgs}.` : `Start ${name}${withArgs}.`;
      return { frame, text: what, key: step.line > 0 }; // not a constructor of the harness
    }
    const tree = isTree(scene.layout);
    frame.node = scene.null ? null : scene.nodes?.find((n) => !n.loose)?.id ?? null;
    if (!parent)
      return { frame, key: true, text: frame.node === null ? `Start ${name} with an empty ${tree ? "tree" : "list"}.`
        : `Start at node ${nodeText(frame.node)}, the ${tree ? "top of the tree" : "head of the list"}${args.length ? `, with ${join(args)}` : ""}.` };

    // Which side: the link that leads here, else (an empty side) the line, else the order of the calls.
    const above = parent.step.scenes.find((s) => LINKED_NODES.includes(s.layout) && s.nodes?.some((n) => n.id === parent.node));
    const down = parent.node && above ? links(above, parent.node) : [];
    if (frame.node) frame.side = down.find((e) => e.to === frame.node)?.label ?? "";
    else if (scene.layout === "BINARY_TREE") {
      const line = at(parent.step.line);
      const named = ["left", "right"].filter((s) => new RegExp(`\\b${s}\\b(?!\\s*=)`).test(line.replace(/^\s*(\w+\s+)*\w+\s*=/, "")));
      const missing = ["left", "right"].filter((s) => !down.some((e) => e.label === s));
      if (named.length === 1) frame.side = named[0];
      else if (missing.length === 1) frame.side = missing[0];
      else frame.side = missing[Math.min(parent.answers.length, 1)] ?? "";
    }
    const from = parent.node ? nodeText(parent.node) : "";
    if (!frame.node) {
      frame.quiet = true;
      const text = !from ? `Call ${name} with nothing.` : tree ? `Node ${from} has no ${frame.side ? frame.side + " " : ""}child.` : `Nothing comes after node ${from}.`;
      return { frame, text, key: false };
    }
    const to = nodeText(frame.node);
    const text = frame.node === parent.node ? `Call ${name} on node ${to}${withArgs}.`
      : !tree ? `Go on to node ${to}${withArgs}.`
      : frame.side === "left" || frame.side === "right" ? `Go to the ${frame.side} child of ${from}: node ${to}${withArgs}.`
      : `Go to node ${to}${from ? `, a child of ${from}` : ""}${withArgs}.`;
    return { frame, text, key: true };
  }

  // A call that library code makes, for the caller's line.
  function calledBack(step: Step, callback: Callback, caller: Frame): { frame: Frame; text: string } {
    const { frame } = call(step, running(step), caller);
    const args = callback.params.flatMap((p) => own(step).filter((v) => v.name === p && !/^0x|^[<(]?\w* object|^</.test(v.value)));
    const said = args.map((v) => `${v.name} = ${short(plain(v.value), 24)}`);
    Object.assign(frame, { callback, aside: !callback.inline, known: new Set(callback.params) });
    const text = callback.orders && said.length === 2 && callback.params.length === 2 ? `Compare ${said[0]} with ${said[1]}.`
      : callback.sorts && said.length === 1 && callback.params.length === 1 ? `Work out the sort key of ${said[0]}.`
      : said.length ? `${frame.name[0].toUpperCase()}${frame.name.slice(1)} runs with ${join(said)}.` : "";
    return { frame, text };
  }
  // Library code calls it again: no step of the caller lies between.
  function callsAgain(step: Step, prior: Step, frame: Frame): boolean {
    if (!frame.callback || step.line !== frame.entry) return false;
    const was = new Map(own(prior).map((v) => [v.name, v.value]));
    return /\breturn\b/.test(at(prior.line)) || frame.callback.params.some((p) => own(step).some((v) => v.name === p && was.get(p) !== v.value));
  }

  // What a sort did, null if the line does not sort all of it or did more than that.
  function sorted(now: Scene, before: Scene, line: number): string | null {
    const how = code.sortsAll(line, now.title);
    if (!how) return null;
    const a = itemsOf(before), b = itemsOf(now);
    if (a.join("\0") === b.join("\0")) return how === "only" && b.length > 1 && !now.total ? `${now.title} was already in order.` : null;
    if (now.total) return `Sort ${now.title}.`;
    if ([...a].sort().join("\0") !== [...b].sort().join("\0")) return null;
    const list = listed(b);
    return list ? `Sort ${now.title}: ${list}.` : `Sort ${now.title}.`;
  }

  // Variables that find a row of a table, but not a cell with another one: a walk
  // over cells is told by its cells.
  const rowsBy = new Map<string, string>();
  for (const s of steps) for (const scene of s.scenes) if (scene.layout === "GRID") for (const m of rowMarkers(scene)) if (!rowsBy.has(m.label)) rowsBy.set(m.label, scene.title);
  for (const s of steps) for (const scene of s.scenes) if (scene.focusNames?.length === 2) for (const n of scene.focusNames) rowsBy.delete(n);
  function rowText(step: Step, name: string, value: string, starts: boolean): string | null {
    const scene = step.scenes.find((s) => s.layout === "GRID" && s.title === rowsBy.get(name));
    if (!scene?.rows?.length || scene.total || !/^-?\d+$/.test(value)) return null;
    const row = Number(value);
    if (row >= scene.rows.length) return `${name} ${starts ? "starts" : "is now"} past the last row of ${scene.title}`;
    if (row < 0) return language === "python" ? null : `${name} ${starts ? "starts" : "is now"} before the first row of ${scene.title}`;
    return `${name} ${starts ? "starts at" : "moves to"} row ${row} (${short(itemsOf(scene)[row].slice(1, -1), 24)})`;
  }

  // "1 + 2 = 3", if the code of the right side really gives what we see.
  function because(code: string | null, before: Step, seen: string, answers?: Value[]): string {
    if (!code) return "";
    let k = 0;
    const known = new Set(steps.flatMap((s) => s.stack.map(functionName)));
    const w = workOut(code, values(before), language, (name) => (known.has(name) ? answers?.[k++] : undefined), types(before));
    const actual = parseValue(seen);
    if (!w || w.value === null || typeof w.value === "object" || w.value !== actual) return "";
    return w.text.replace("−", "-") === show(w.value) ? "" : `${w.text} ${typeof w.value === "boolean" ? "is" : "="} ${show(w.value)}`;
  }

  function finish(done: Frame, step: Step, parent?: Frame): { text: string; why: string; key: boolean; gave?: Moment["gave"] } {
    const raw = step.returned === undefined ? undefined : plain(step.returned);
    const address = step.returned && /0x[0-9a-fA-F]*[1-9a-fA-F][0-9a-fA-F]*/.exec(step.returned)?.[0];
    const nothing = raw === undefined || (raw === "null" && !/return\s+(None|nullptr|NULL|nil|null)\b/.test(result.code));
    const value = nothing ? null : address ? (nodeName.has(address) ? `node ${nodeText(address)}` : null) : short(raw!, 24);
    const code = done.returnLine ? returned(at(done.returnLine), language) : null;
    const why = value && !address && !done.quiet ? because(code, done.step, step.returned!, done.answers) : "";
    if (step.returned !== undefined && parent) {
      const v = parseValue(step.returned);
      if (v !== undefined) parent.answers.push(v);
    }
    const to = parent?.node && done.node && parent.node !== done.node ? ` to ${nodeText(parent.node)}` : "";
    if (done.quiet && parent?.node) {
      const place = done.side ? `Node ${nodeText(parent.node)} has no ${done.side} child` : `Nothing comes after node ${nodeText(parent.node)}`;
      return { text: value && value !== "null" ? `${place}, so that side gives ${value}.` : `${place}.`, why: "", key: !!value && value !== "null" };
    }
    if (done.node && address === done.node) return { text: `Node ${nodeText(done.node)} is done.${to ? ` Back${to}.` : ""}`, why, key: true, gave: { node: done.node, value: null } };
    if (done.node) {
      const text = value ? `Node ${nodeText(done.node)} is done. It gives ${value} back${to}.` : `Node ${nodeText(done.node)} is done.${to ? ` Back${to}.` : ""}`;
      return { text, why, key: true, gave: { node: done.node, value: value && value.length <= 8 && !address && value !== "null" ? value : null } };
    }
    const given = value && value !== "null";
    if (done.vertex !== undefined) {
      const back = parent?.vertex !== undefined && parent.vertex !== done.vertex ? parent.vertex : "";
      return { text: `Node ${done.vertex} is done.${given ? ` It gives ${value} back${back && ` to node ${back}`}.` : back && ` Back to node ${back}.`}`, why, key: true };
    }
    return { text: given ? `${done.label} gives back ${value}.` : `${done.label} is done.`, why, key: done.step.line > 0 && (!!given || done.acted) };
  }

  function cellChanges(now: Scene, before: Scene, line: string, prior: Step): { text: string; why: string }[] {
    const a = itemsOf(before), b = itemsOf(now);
    const name = now.title;
    if (now.layout === "MAP_SET") {
      const was = new Map(before.cells!.map((c) => { const e = entry(c); return [e.key, e.value]; }));
      const is = new Map(now.cells!.map((c) => { const e = entry(c); return [e.key, e.value]; }));
      const out: string[] = [];
      for (const [k, v] of is)
        if (!was.has(k)) out.push(v ? `Store ${k} → ${v} in ${name}.` : `Add ${k} to ${name}.`);
        else if (was.get(k) !== v) out.push(`In ${name}, ${k} goes from ${was.get(k)} to ${v}.`);
      for (const k of was.keys()) if (!is.has(k)) out.push(`Remove ${k} from ${name}.`);
      return out.slice(0, 2).map((text) => ({ text, why: "" }));
    }
    if (a.join("\0") === b.join("\0")) return [];
    if (!b.length && a.length && new RegExp(`(^|\\W)${name}\\s*=[^=]`).test(line)) return [{ text: `${name} starts empty again.`, why: "" }];
    if (!b.length && a.length > 1) return [{ text: `${name} is empty now.`, why: "" }];
    const smallest = now.layout === "HEAP" && b.length ? ` ${b[0]} is on top.` : "";
    if (now.layout === "HEAP") {
      const added = extraValue(b, a), gone = extraValue(a, b);
      if (added !== null) return [{ text: `Add ${added} to the heap.${smallest}`, why: "" }];
      if (gone !== null) return [{ text: `Take ${gone} off the heap.${smallest}`, why: "" }];
    }
    const added = extra(b, a, /left\(|front\(|insert\(\s*0/.test(line));
    const gone = extra(a, b, /left\(|front\(|pop\(\s*0|del |remove\(/.test(line) || (now.layout === "QUEUE" && !/pop\(\s*\)|back\(/.test(line)) || /\bqueue</.test(now.type));
    if (added >= 0) {
      const v = short(b[added], 24), last = added === b.length - 1;
      return [{ why: "", text: now.layout === "STACK" && last ? `Put ${v} on top of ${name}.`
        : (now.layout === "QUEUE" || now.layout === "STACK") && (last || added === 0) ? `${v} joins the ${last ? "back" : "front"} of ${name}.` : `Add ${v} to ${name}.` }];
    }
    if (gone >= 0) {
      const v = short(a[gone], 24), left = b.length ? "" : ` ${name} is empty now.`;
      const last = gone === a.length - 1, ends = now.layout === "QUEUE" || now.layout === "STACK";
      const text = now.layout === "STACK" && last ? `Take ${v} off the top of ${name}.`
        : ends && (gone === 0 || last) ? `Take ${v} from the ${gone === 0 ? "front" : "back"} of ${name}.` : `Remove ${v} from ${name}.`;
      return [{ why: "", text: text + left }];
    }
    if (a.length !== b.length) return [{ text: `${name} changes.`, why: "" }];
    const diff = a.map((_, i) => i).filter((i) => a[i] !== b[i]);
    if (diff.length === 2 && a[diff[0]] === b[diff[1]] && a[diff[1]] === b[diff[0]] && !/\+\+|--|[-+*/]=/.test(line))
      return [{ text: `Swap ${a[diff[0]]} and ${a[diff[1]]}.`, why: "" }];
    if (diff.length > 2) return [{ text: `${name} changes in ${diff.length} places.`, why: "" }];
    return diff.map((i) => ({
      text: `${name}[${i}] becomes ${short(b[i], 24)} (it was ${short(a[i], 24)}).`,
      why: because(assigned(line, name, language), prior, b[i]),
    }));
  }

  function gridChanges(now: Scene, before: Scene, line: string, prior: Step): { text: string; why: string }[] {
    const texts = (s: Scene) => (s.rows ?? []).map((row) => row.filter(Boolean).join(", "));
    const a = texts(before), b = texts(now);
    if (b.length > a.length) return [{ text: `Add the row ${b.at(-1) || "(empty)"} to ${now.title}.`, why: "" }];
    if (b.length < a.length) {
      const gone = extra(a, b, /left\(|front\(|pop\(\s*0/.test(line));
      const left = b.length ? "" : ` ${now.title} is empty now.`;
      return [{ text: (gone < 0 ? `${now.title} gets shorter.` : `Take the row ${a[gone] || "(empty)"} out of ${now.title}.`) + left, why: "" }];
    }
    const old = new Map(tableCells(before).map((n) => [n.id, n.label]));
    const diff = tableCells(now).filter((n) => old.has(n.id) && old.get(n.id) !== n.label);
    if (diff.length > 2) return [{ text: `${now.title} changes in ${diff.length} places.`, why: "" }];
    return diff.map((n) => {
      const [r, c] = n.id.split(",");
      return { text: `${now.title}[${r}][${c}] becomes ${n.label} (it was ${old.get(n.id)}).`, why: because(assigned(line, now.title, language), prior, n.label) };
    });
  }

  function linkChanges(step: Step, prior: Step): string[] {
    const collect = (s: Step) => {
      const nodes = new Map<string, { to: Map<string, string>; label: string; layout: string }>();
      for (const scene of s.scenes) {
        if (!LINKED_NODES.includes(scene.layout)) continue;
        for (const n of scene.nodes ?? [])
          if (!nodes.has(n.id)) nodes.set(n.id, { label: n.label, layout: scene.layout, to: new Map(links(scene, n.id).map((e) => [e.label, e.to])) });
      }
      return nodes;
    };
    const was = collect(prior), out: string[] = [];
    for (const [id, n] of collect(step)) {
      const o = was.get(id);
      if (!o || !nodeName.has(id)) continue;
      if (o.label !== n.label) out.push(`Node ${o.label}'s value becomes ${n.label}.`);
      for (const side of new Set([...o.to.keys(), ...n.to.keys()])) {
        const to = n.to.get(side);
        if (o.to.get(side) === to || (to && !nodeName.has(to))) continue;
        const target = to ? `node ${nodeText(to)}` : "nothing";
        out.push(isTree(n.layout) ? `The ${side} child of ${nodeText(id)} is now ${target}.`
          : side === "next" ? `Node ${nodeText(id)} now points to ${target}.` : `${side} of node ${nodeText(id)} is now ${target}.`);
      }
    }
    return out.slice(0, 3);
  }

  // C, C++ and Rust debuggers show a local before the line that sets it has run.
  const early = language === "c" || language === "cpp" || language === "rust";
  function changes(step: Step, prior: Step, frame: Frame, justReturned: string | undefined, ended = false): { texts: string[]; why: string; key: boolean } {
    const line = at(prior.line);
    const texts: string[] = [];
    const before = new Set(own(prior).map((v) => v.name));
    const wasSet = new Set([...frame.known, ...members]);
    // Still on a "for" line: its variable has no value of its own yet.
    const starting = early && prior.line === step.line && /^\s*for\b/.test(line);
    for (const v of own(step))
      if (v.member) { if (!early || has(line, v.name)) members.add(v.name); }
      else if (!early || (has(line, v.name) && !starting)) frame.known.add(v.name);
      else if (!before.has(v.name) && !paramsOf(frame.name).includes(v.name)) frame.known.delete(v.name); // back in scope, with an old value
    const ownNames = new Set(own(step).map((v) => v.name));
    const isSet = (name: string) => frame.known.has(name) || members.has(name) || !ownNames.has(name);
    let why = "", key = false;
    const titles = new Set(step.scenes.map((s) => s.title));
    for (const now of step.scenes) {
      if (!isSet(now.title)) continue;
      // What was there before a variable was set is no value.
      const fresh = early && ownNames.has(now.title) && !wasSet.has(now.title);
      const before = fresh ? undefined : prior.scenes.find((s) => s.title === now.title && s.layout === now.layout);
      if (LINKED_NODES.includes(now.layout) || now.layout === "RECURSION" || now.layout === "GRAPH") continue;
      if (!before) {
        const isNew = fresh || !prior.vars.some((v) => v.name === now.title);
        if (!isNew) continue;
        const size = now.rows?.length ?? now.cells?.length ?? 0;
        if (size && now.rows?.[0].length) { texts.push(`${now.title} is a table with ${size} rows and ${now.rows[0].length} columns.`); key = true; }
        else texts.push(size && !/\*/.test(now.type) ? `${now.title} starts with ${size === 1 ? "one value" : `${size} values`}.` : `${now.title} starts empty.`);
        continue;
      }
      const order = sorted(now, before, prior.line);
      if (order) { texts.push(order); key = true; continue; }
      for (const c of now.layout === "GRID" ? gridChanges(now, before, line, prior) : cellChanges(now, before, line, prior)) {
        texts.push(c.text);
        why ||= c.why;
        key = true;
      }
    }
    for (const t of linkChanges(step, prior)) { texts.push(t); key = true; }
    for (const now of step.scenes) {
      if (now.layout !== "GRAPH" || !isSet(now.title)) continue;
      const before = prior.scenes.find((s) => s.title === now.title && s.layout === "GRAPH");
      if (!before) {
        if (!prior.vars.some((v) => v.name === now.title)) texts.push(`${now.title} starts ${now.nodes?.length ? `with ${now.nodes.length} nodes` : "empty"}${now.edges?.length ? "" : " and no connections"}.`.replace("empty and no connections", "empty"));
        continue;
      }
      const old = new Set((before.edges ?? []).map((e) => `${e.from}>${e.to}`));
      const added = (now.edges ?? []).filter((e) => !old.has(`${e.from}>${e.to}`));
      for (const e of added.slice(0, 2)) texts.push(`Connect ${nodeName.get(e.from) ?? e.from} to ${nodeName.get(e.to) ?? e.to}${old.has(`${e.to}>${e.from}`) ? " as well: now it goes both ways" : ""}.`);
      key ||= added.length > 0;
    }
    if (ended) return { texts, why: "", key };

    const old = new Map(own(prior).filter((v) => !early || wasSet.has(v.name)).map((v) => [v.name, v.value]));
    const watched = new Set(step.watches.map((w) => w.name));
    const moved: string[] = [], simple: string[] = [];
    let showSimple = false;
    for (const v of own(step)) {
      const was = old.get(v.name);
      if (was === v.value || v.name === "_" || !isSet(v.name)) continue;
      const place = pointsAt(step, v.name);
      if (place && !titles.has(v.name) || place && was !== undefined) {
        const oldPlace = pointsAt(prior, v.name);
        if (oldPlace?.node === place.node || !nodeName.has(place.node)) continue;
        if (justReturned && justReturned === place.node) continue;
        if (was === undefined && place.node === frame.node && isTree(place.scene.layout)) continue; // the node this call is about
        moved.push(`${v.name} ${was === undefined ? "starts at" : "moves to"} node ${nodeText(place.node)}`);
        key = true;
        continue;
      }
      if (titles.has(v.name)) continue;
      if (plain(v.value) === "null") {
        if (was !== undefined && plain(was) !== "null" && pointsAt(prior, v.name)) { moved.push(`${v.name} reaches the end (null)`); key = true; }
        else simple.push(`${v.name} is null`);
        continue;
      }
      const vertex = vertexAt(step, v.name);
      if (vertex) {
        moved.push(vertex.next ? `look at neighbour ${vertex.label}` : `${v.name} ${was === undefined ? "starts at" : "moves to"} node ${vertex.label}`);
        key ||= !vertex.next;
        continue;
      }
      const array = step.scenes.find((s) => s.pointers.some((p) => p.label === v.name));
      const spot = array?.pointers.find((p) => p.label === v.name)?.at;
      if (array && spot !== undefined && array.cells?.[spot]) {
        moved.push(`${v.name} ${was === undefined ? "starts at" : "moves to"} position ${spot} (value ${short(array.cells[spot].value, 16)})`);
        why ||= because(assigned(line, v.name, language), prior, v.value);
        key = true;
        continue;
      }
      const row = rowText(step, v.name, v.value, was === undefined);
      if (row) {
        moved.push(row);
        why ||= because(assigned(line, v.name, language), prior, v.value);
        key = true;
        continue;
      }
      if (justReturned !== undefined && v.value === justReturned) continue; // said when the call ended
      const value = plain(v.value);
      if (value.length > 24 || /^[{<]|^0x|^[A-Z]\w+$/.test(value)) continue;
      simple.push(was === undefined ? `${v.name} is ${value}` : `${v.name} goes from ${plain(was)} to ${value}`);
      why ||= because(assigned(line, v.name, language), prior, v.value);
      showSimple ||= !!v.member || watched.has(v.name) || !step.scenes.length; // with nothing drawn, the values are the story
    }
    if (moved.length) texts.push(join(moved.slice(0, 3)).replace(/^look/, "Look") + ".");
    if (simple.length) texts.push(join(simple.slice(0, 3)) + ".");
    return { texts, why, key: key || showSimple };
  }

  // At the end of an "if" block some debuggers stop on its first line again.
  function leavesBlock(line: number, from: number): boolean {
    if (from <= line) return false;
    const indent = (n: number) => /^\s*/.exec(at(n))![0].length;
    for (let n = line + 1; n <= from; ++n) if (at(n).trim() && indent(n) <= indent(line)) return false;
    return true;
  }

  function test(prior: Step, step: Step, frame: Frame, earlier?: Step): { text: string; why: string; key: boolean; checks?: Check[] } | null {
    const c = condition(at(prior.line), language);
    if (!c || prior.line === frame.back || (c.kind === "if" && earlier && leavesBlock(prior.line, earlier.line))) return null;
    const work = (code: string, s = prior) => workOut(code, values(s), language, undefined, types(s));
    const ran = wentIn(lines, prior.line, step.line, language, (code, after) => work(code, after ? step : prior)?.value);
    const first = !frame.looped.has(prior.line);
    if (c.kind === "while" && ran) frame.looped.add(prior.line);
    const w = work(c.code);
    // What the lines do not confirm is not told: a wrong reason is worse than none.
    if (!w || ran === null || isTrue(w.value, language) !== ran) return null;
    const yes = ran;
    // Worth a stop when it looks into the data, or ends a loop.
    const data = /[\[.]|->|\bin\b/.test(c.code.replace(/\.(size|length|len|empty|is_empty)\(\)/g, "")) && !/null|None|nil/i.test(c.code) && !/^(not |!)?[\w.>-]+$/.test(c.code);
    const objects = /^not \S+$/.test(w.text) || /\bnull\b/.test(w.text) || w.text === show(w.value) || !w.text.includes(" ");
    const words = (t: string) => t.replace(/ = /g, " equal to ").replace(/ ≠ /g, " different from ");
    const ends = first ? "The loop does not start" : "The loop ends", now = first ? "" : " any more";
    const bare = /^\w+$/.test(c.code) ? `${c.code} is ${Array.isArray(w.value) ? "empty" : show(w.value)}` : "";
    if (c.kind === "while" && !yes && bare) return { text: `${ends}: ${bare}.`, why: "", key: true };
    if (c.kind === "while")
      return { text: yes ? "The loop goes on." : `${ends}: ${objects ? c.code : w.deciding?.text ?? w.text} is not true${now}.`, why: yes && !objects ? w.text : "", key: !yes };
    const end = yes ? "Yes." : "No.";
    const number = /^(!|not )?\s*([\w[\].>-]+)$/.exec(c.code); // "if (color[v])"
    const held = number ? work(number[2])?.value : undefined;
    if (number && typeof held === "number") return { text: `Is ${number[2]} ${number[1] ? "zero" : "set"}? ${yes ? "Yes" : "No"}, it is ${held}.`, why: "", key: data };
    if (objects) return { text: `Is ${c.code} true? ${end}`, why: "", key: data };
    if (w.joins === "mixed") return { text: `Is the whole condition true? ${end}`, why: "", key: data, checks: w.checks };
    if ((w.parts ?? 1) > 1 && !w.deciding)
      return { text: yes ? `${w.parts === 2 ? "Both" : `All ${w.parts}`} conditions are true.` : `${w.parts === 2 ? "Neither condition" : `None of the ${w.parts} conditions`} is true.`, why: "", key: data, checks: w.checks };
    return { text: `Is ${words(w.deciding?.text ?? w.text)}? ${end}`, why: w.checks?.length === 1 ? w.checks[0].code : "", key: data, checks: w.checks };
  }

  // ── The run ────────────────────────────────────────────────────────────────
  const frames: Frame[] = [];
  const out: Moment[] = [];
  // Whether the line that called back, or sorts, is still at work: what a list
  // holds in the middle of a sort is no news.
  function busy(step: Step, i: number, top: Frame): boolean {
    const before = steps[i - 1];
    if (top.since === undefined && before.line === step.line && step.scenes.some((s) => code.sortsAll(step.line, s.title))) top.since = i - 1;
    if (top.since === undefined) return false;
    const line = steps[top.since].line;
    return step.line >= line && step.line <= code.statement(line).end;
  }
  let justReturned: string | undefined;
  for (let i = 0; i < steps.length; ++i) {
    const edits = editsAt(result, i);
    const step = edits.length ? unedited(steps[i], edits) : steps[i], prior = steps[i - 1];
    for (const s of step.scenes) for (const n of s.nodes ?? []) if (!n.loose || nodeName.has(n.id)) nodeName.set(n.id, n.label);
    let m: { text: string; why: string; key: boolean; gave?: Moment["gave"]; left?: string; checks?: Check[] } = { text: "", why: "", key: false };
    const depth = step.stack.length;
    let ended = false; // a call the answer made itself
    let same = depth === frames.length; // the function that ran the last line still runs
    if (!frames.length && depth) {
      const c = call(step, functionName(step.stack[0]));
      frames.push(c.frame);
      m = { text: c.text, why: "", key: true };
    } else if (depth > frames.length) {
      const caller = frames[frames.length - 1];
      const callback = prior && depth === frames.length + 1 ? code.callback(step.stack[0], step.line, prior.line) : null;
      if (callback) {
        const c = calledBack(step, callback, caller);
        caller.since ??= i - 1;
        frames.push(c.frame);
        m = { ...m, text: c.text };
      }
      while (frames.length < depth) {
        const c = call(step, depth - frames.length === 1 ? running(step) : functionName(step.stack[depth - 1 - frames.length]), frames[frames.length - 1]);
        frames.push(c.frame);
        m = { text: c.text, why: "", key: c.key };
      }
      justReturned = undefined;
    } else if (depth < frames.length) {
      while (frames.length > depth) {
        const done = frames.pop()!;
        const left = done.vertex;
        if (done.callback && frames.length) {
          same = frames.length === depth;
          continue;
        }
        ended ||= !done.aside;
        if (!frames.length) {
          const answer = result.answer ?? (step.returned && !/0x/.test(step.returned) && plain(step.returned) !== "null" ? step.returned : "");
          m = { text: answer ? `Finished. The answer is ${short(plain(answer), 80)}.` : "Finished.", key: true,
                why: done.returnLine && step.returned ? because(returned(at(done.returnLine), language), done.step, step.returned, done.answers) : "" };
          if (done.node) m.gave = { node: done.node, value: answer && answer.length <= 8 ? answer : null };
        } else {
          m = finish(done, step, frames[frames.length - 1]);
          // What the function's last line did shows only now.
          const last = changes(step, steps[done.since ?? i - 1], done, undefined, true);
          if (last.key) m = { ...m, text: `${last.texts.join(" ")} ${m.text}`, key: true };
          const caller = frames[frames.length - 1];
          if (frames.length === depth) {
            const before = new Map(own(caller.step).map((v) => [v.name, v.value]));
            // What the caller's line did before the call: "n++; dfs(r, c);"
            const line = at(caller.step.line);
            const done = own(step).filter((v) => !v.member && caller.known.has(v.name) && before.has(v.name) && before.get(v.name) !== v.value && /^-?[\d.]+$/.test(v.value) && v.value !== step.returned && has(line, v.name));
            if (done.length)
              m = { ...m, text: `${m.text} ${join(done.map((v) => `${v.name} went from ${before.get(v.name)} to ${v.value}`))}.`, key: true };
            caller.back = step.line === caller.step.line ? step.line : 0;
          }
        }
        m.left = left;
      }
      justReturned = same ? undefined : step.returned;
      if (frames.length) frames[frames.length - 1].step = step;
    }
    if (same && depth && prior && callsAgain(step, prior, frames[depth - 1])) {
      const c = calledBack(step, frames.pop()!.callback!, frames[depth - 2]);
      frames.push(c.frame);
      m = { ...m, text: c.text };
    } else if (same && depth && prior && busy(step, i, frames[depth - 1])) {
      m = { text: "", why: "", key: false };
    } else if (same && depth && prior) {
      const top = frames[depth - 1];
      // The whole of a line that called back is told now, against what was there before it.
      const from = top.since ?? i - 1, before = steps[from];
      top.since = undefined;
      const c = changes(step, before, top, justReturned);
      const t = before.line === step.line ? null : test(before, step, top, steps[from - 1]);
      if (before.line !== step.line) top.back = 0;
      if (before.line !== step.line || c.texts.length) justReturned = undefined;
      if (c.key) top.acted = true;
      if (c.texts.length && (c.key || !t?.key)) m = { text: c.texts.slice(0, 3).join(" "), why: c.why, key: c.key };
      else if (t) m = t;
      top.step = step;
      top.answers = before.line === step.line ? top.answers : /\breturn\b/.test(at(step.line)) ? [] : top.answers;
      const grid = step.scenes.find((s) => s.layout === "GRID" && s.focusNames?.length === 2);
      if (grid && top.cell !== undefined) top.cell = `${grid.focusRow},${grid.focusCol}`;
    }
    const top = frames[depth - 1];
    if (top?.aside && !ended) m.key = false;
    if (edits.length) {
      const said = edits.map((e) => `You set ${e.name} to ${e.after || e.value}${e.before && e.before !== e.after ? ` (it was ${e.before})` : ""}.`);
      m = { ...m, text: [m.text, ...said].filter(Boolean).join(" "), key: true };
      if (top) {
        top.step = steps[i];
        for (const e of edits) top.known.add(e.name.replace(/\[.*/, ""));
      }
    }
    if (top && /\breturn\b/.test(at(step.line))) top.returnLine = step.line;
    // What a program prints is its answer.
    if (result.stdin !== undefined && step.stdout?.trim()) {
      const lines = step.stdout.trim().split("\n");
      m = { ...m, text: `${m.text} Print ${short(lines[0], 60)}${lines.length > 1 ? ` and ${lines.length - 1} more line${lines.length > 2 ? "s" : ""}` : ""}.`.trim(), key: true };
    }
    out.push({
      ...m,
      text: m.text.replace(/\s+/g, " "),
      line: (prior?.line || step.line) ?? 0,
      calls: frames.map(({ name, label, node, vertex, cell }) => ({ name, label, node, vertex, cell })),
      known: new Set(top?.known),
    });
  }
  const last = out[out.length - 1];
  if (last && result.ended) {
    last.text = `${last.text} ${endingText(result)}`.trim();
    last.line = result.ended.line || last.line;
    last.key = true;
  }
  return out;
}

function endingText({ ended, steps }: Result): string {
  const where = ended!.line ? `on line ${ended!.line}` : "outside your answer";
  if (ended!.how === "crashed") return `The program crashes ${where}: ${ended!.reason ?? "no reason was given"}${/[.!?]$/.test(ended!.reason ?? "") ? "" : "."}`;
  if (ended!.how === "stalled") return `The program is still busy ${where}, so CRIX stopped waiting. Is it an endless loop?`;
  return `CRIX stops after ${steps.length} steps. The program was not finished: try a smaller input.`;
}

// The steps to stop at: those that matter, or every one.
export function stops(moments: Moment[], all: boolean): number[] {
  const every = moments.map((_, i) => i);
  if (all) return every;
  const key = every.filter((i) => moments[i].key);
  return key.length > 1 ? key : every;
}
