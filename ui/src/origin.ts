// Where a wrong output comes from: from the line that gave it back through the
// lines that made its values, as far as the run shows. Steps show the state
// before their line runs. Nothing here says what the mistake is, only what happened.
import { assigned, condition, parameters, parseValue, returned, show, uncommented, upTo, workOut, type Value } from "./expr";
import { splitEntry } from "./layout";
import type { Result, Step } from "./protocol";
import { typesOf, valuesOf } from "./story";

export interface Cause {
  step: number; // where to look: the state its line left
  line: number;
  text: string;
  why: string; // the calculation, or the condition that led there; "" if not known
  note: string; // a line that could have changed it, and did not run
}
interface Ref { name: string; path: (number | string)[] } // best, dp[2][3], seen["a"]
type Source = { at: number; ref: Ref } | { call: number }; // a value as it was at a step, or what a call gave back

const MOST = 7;
const label = (r: Ref) => r.name + r.path.map((p) => `[${typeof p === "string" ? show(p) : p}]`).join("");
const same = (a: Value | undefined, b: Value | undefined) => JSON.stringify(a) === JSON.stringify(b);
const has = (text: string, name: string) => new RegExp(`(^|[^\\w.])${name}($|\\W)`).test(text);
const READS = /\bcin\b|\bscanf\b|\bgetline\b|\binput\s*\(|\bstdin\b|\bread_line\b|\bScan\w*\s*\(/;
const FUNCTION = /^\s*(?:async\s+)?(?:def|fn|func|pub fn)\b/;

// Parts between commas that are in no brackets or quotes.
export function parts(text: string): string[] {
  const out: string[] = [];
  let depth = 0, from = 0;
  for (let i = 0; i < text.length; ++i) {
    const quoted = /^(?:'(?:\\.|[^\\'])*'|"(?:\\.|[^"\\])*")/.exec(text.slice(i))?.[0];
    if (quoted) i += quoted.length - 1;
    else if ("([{".includes(text[i])) ++depth;
    else if (")]}".includes(text[i])) --depth;
    else if (text[i] === "," && !depth) { out.push(text.slice(from, i).trim()); from = i + 1; }
  }
  return [...out, text.slice(from).trim()].filter(Boolean);
}

export function brief(v: Value | undefined): string {
  if (v === undefined) return "";
  const text = Array.isArray(v) ? `[${v.map(brief).join(", ")}]` : v && typeof v === "object" ? "" : show(v);
  return text.length > 40 ? text.slice(0, 39) + "…" : text;
}

export function origin(result: Result): Cause[] {
  const { steps, language, check } = result;
  if (check?.how !== "wrong" || !steps.length) return [];
  const cLike = language === "c" || language === "cpp";
  const early = cLike || language === "rust"; // a local is shown before the line that sets it
  const lines = result.code.split("\n").map((l) => uncommented(l, language).replace(/\b(?:self\.|this->)/g, ""));
  const code = (i: number) => lines[steps[i].line - 1] ?? "";

  // ── Calls: which one each step belongs to ──
  const frame: number[] = [], first: number[] = [], last: number[] = [], parent: number[] = [];
  const open: number[] = [];
  steps.forEach((s, i) => {
    const before = steps[i - 1];
    while (open.length > s.stack.length) open.pop();
    // One call after the other from the same line: the caller has no step in between.
    if (before && open.length === s.stack.length && before.stack.length === s.stack.length && (s.returned !== undefined || before.stack[0] !== s.stack[0])) open.pop();
    while (open.length < s.stack.length) {
      parent.push(open.at(-1) ?? -1);
      open.push(first.push(i) - 1);
    }
    const f = open.at(-1) ?? -1;
    frame.push(f);
    if (f >= 0) last[f] = i;
  });
  // The state a line left: the next step of the same call, past the calls the line made.
  const after = (i: number) => {
    for (let j = i + 1; j <= (last[frame[i]] ?? -1); ++j) if (frame[j] === frame[i]) return j;
    return Math.min(i + 1, steps.length - 1);
  };

  // Where the work on this line began: after a call, debuggers stop at the caller's line again.
  const began = (i: number) => {
    for (let p = i - 1; steps[i].returned !== undefined && p >= (first[frame[i]] ?? 0); --p)
      if (frame[p] === frame[i]) {
        if (steps[p].line !== steps[i].line) break;
        i = p;
      }
    return i;
  };
  const called = (i: number) => (steps[i].stack[0] ?? "").replace(/::\{closure.*$/, "").split(/[.:]+/).pop()!; // "main.largest", "Solution::f"

  // ── Values ──
  const cache = new Map<number, Map<string, Value>>();
  const values = (i: number) => {
    let v = cache.get(i);
    if (!v) cache.set(i, (v = valuesOf(steps[i])));
    return v;
  };
  const read = (i: number, { name, path }: Ref): Value | undefined => {
    let v: Value | undefined = values(i).get(name);
    if (typeof path[0] === "string" || (v === undefined && path.length)) {
      const cells = steps[i].scenes.find((s) => s.title === name && s.layout === "MAP_SET")?.cells;
      const found = cells?.map((c) => splitEntry(c.value)).find((e) => e && same(parseValue(e.key), path[0]));
      return found && path.length === 1 ? parseValue(found.value) : undefined;
    }
    for (const p of path) {
      if (typeof p !== "number" || !(Array.isArray(v) || typeof v === "string")) return undefined;
      v = v[p];
    }
    return v;
  };
  const work = (text: string, i: number) => workOut(text, values(i), language, undefined, typesOf(steps[i]));

  // ── Code ──
  const names = new Set(steps.flatMap((s) => s.vars.map((v) => v.name)).concat(steps.flatMap((_, i) => [...values(i).keys()])));
  // What a line gives back; in Rust the last expression does, without the word.
  const back = (line: string) => returned(line, language) ?? (language === "rust" && /^\s*[^\s{}].*[^;{},]\s*$/.test(line) && !/^\s*(?:let|for|while|if|loop|match|fn|pub|#)\b/.test(line) ? line.trim() : null);
  // The variables and elements an expression uses, with its indexes worked out.
  const refs = (text: string, i: number): Ref[] => {
    const out: Ref[] = [];
    const bare = text.replace(/'(?:\\.|[^\\'])*'|"(?:\\.|[^"\\])*"/g, (q) => " ".repeat(q.length));
    for (const m of bare.matchAll(/(?<![\w.]|->|::)([A-Za-z_]\w*)/g)) {
      let at = m.index + m[0].length;
      const ref: Ref = { name: m[1], path: [] };
      if (!names.has(m[1]) || /^\s*\(/.test(bare.slice(at)) || /\b(?:len|size)\(\s*$/.test(bare.slice(0, m.index)) || /^\.(?:size|length|len|empty|is_empty)\(/.test(bare.slice(at))) continue;
      while (bare[at] === "[") {
        const inside = upTo(text.slice(at), "[", "]"), k = work(inside, i)?.value;
        at += inside.length + 2;
        if (typeof k !== "number" && typeof k !== "string") break;
        const list = read(i, ref);
        ref.path.push(typeof k === "number" && k < 0 && language === "python" && Array.isArray(list) ? k + list.length : k);
      }
      // What an index is made of is in the name already: "dp[2]".
      const before = bare.slice(0, m.index);
      const indexes = (before.match(/\w\s*\[/g) ?? []).length > (before.match(/\]/g) ?? []).length;
      if (!indexes && !out.some((r) => label(r) === label(ref))) out.push(ref);
    }
    return out;
  };
  // Of "max(a, b)" only what gave the value.
  const deciding = (text: string, i: number, value: Value | undefined): string => {
    const m = /^(?:std::)?(max|min)\s*(?:<[\w\s]+>\s*)?(?=\()/.exec(text);
    const inside = m && upTo(text.slice(m[0].length), "(", ")");
    if (!inside || m[0].length + inside.length + 2 !== text.length) return text;
    const all = parts(inside.replace(/^\{(.*)\}$/, "$1")), worth = all.map((p) => work(p, i)?.value);
    return all.length < 2 || worth.includes(undefined) || !worth.includes(value!) ? text : all.filter((_, k) => worth[k] === value).join(", ");
  };
  // What a line gives a variable or an element: the right side, "" if it does so in another way, null if it does not.
  const gives = (line: string, ref: Ref, i: number): string | null => {
    if (/^\s*for\b/.test(line)) return null; // told by its values
    const whole = /^(\s*(?:let\s+)?(?:mut\s+)?\(?[\w\s,[\]]+?\)?)\s*:?=(?!=)\s*(.+?);?\s*$/.exec(line);
    const left = whole && !cLike ? parts(whole[1].replace(/^\s*(?:let\s+)?\(?|\)\s*$/g, "")) : [];
    if (left.length > 1) { // a, b = b, a + b
      const at = left.findIndex((l) => label(refs(l, i)[0] ?? { name: l, path: [] }) === label(ref));
      const right = parts(whole![2].replace(/^\((.*)\)$/, "$1"));
      return at < 0 ? null : right.length === left.length ? right[at] : "";
    }
    const target = new RegExp(`(?:^|[^\\w.])${ref.name}((?:\\s*\\[)?)`, "g");
    for (const m of line.matchAll(target)) {
      let at = m.index + m[0].length - (m[1] ? 1 : 0);
      const path: (number | string | undefined)[] = [];
      while (line[at] === "[") {
        const inside = upTo(line.slice(at), "[", "]"), k = work(inside, i)?.value;
        path.push(typeof k === "number" || typeof k === "string" ? k : undefined);
        at += inside.length + 2;
      }
      const rest = line.slice(at);
      const step = /^\s*(?:\+\+|--)/.exec(rest) || (!path.length && /(?:\+\+|--)\s*$/.test(line.slice(0, m.index + m[0].length - ref.name.length)));
      if (!step && !/^\s*(?:(?::\s*[\w<>[\], ]+)?=(?!=)|:=|(?:[-+*/%&|^]|\/\/|<<|>>)=)/.test(rest)) continue;
      if (path.length !== ref.path.length || path.some((p, k) => p !== ref.path[k] && !(typeof p === "number" && p < 0))) continue;
      if (step) return `${label(ref)} ${/\+\+/.test(line) ? "+" : "-"} 1`;
      const right = assigned(line, ref.name, language);
      return right === null ? "" : cLike ? parts(right)[0] ?? "" : right; // "long long best = 0, sum = 0;"
    }
    return null;
  };

  // The condition a line is under, or that its own line begins with.
  const indent = (n: number) => /^\s*/.exec(lines[n - 1])![0].length;
  const under = (n: number, self = true): { line: number; code: string; not: boolean } | null => {
    const own = self ? condition(lines[n - 1] ?? "", language) : null;
    if (own) return { line: n, code: own.code, not: false };
    let depth = indent(n);
    for (let k = n - 1; k > 0 && depth > 0; --k) {
      const line = lines[k - 1];
      if (!line.trim() || indent(k) >= depth || /^\s*\{\s*$/.test(line)) continue;
      if (FUNCTION.test(line)) return null;
      const c = condition(line, language);
      if (c) return { line: k, code: c.code, not: false };
      if (/^\s*(?:\}\s*)?else\b/.test(line)) {
        for (let j = k - 1; j > 0; --j) {
          const above = indent(j) === indent(k) ? condition(lines[j - 1], language) : null;
          if (above) return { line: j, code: above.code, not: true };
        }
        return null;
      }
      depth = indent(k);
    }
    return null;
  };
  // How that condition came out when it was last looked at, up to step `i` of this call.
  const tested = (n: number, i: number, from = first[frame[i]], self = true): { went: boolean; holds: boolean; text: string; code: string; step: number } | null => {
    const c = under(n, self);
    if (!c) return null;
    for (let h = i; h >= from; --h) {
      if (frame[h] !== frame[i] || steps[h].line !== c.line) continue;
      const w = work(c.code, h);
      if (!w) return null;
      const by = w.deciding ?? { text: w.text, code: c.code };
      return { step: h, went: (typeof w.value === "string" ? w.value !== "" : !!w.value) !== c.not, holds: !!w.value, text: by.text, code: by.code || c.code };
    }
    return tested(c.line, i, from, false); // not even looked at: the one around it
  };

  // ── Who made a value ──
  // The step whose line gave `ref` the value it has at step `at`; -1 if none did.
  const maker = (ref: Ref, at: number): number => {
    const mine = steps[at].vars.some((v) => v.name === ref.name && !v.outer);
    const search = (own: boolean): number => {
      for (let j = at - 1; j >= (own ? first[frame[at]] : 0); --j) {
        if (own && frame[j] !== frame[at]) continue;
        const line = code(j), end = own ? after(j) : j + 1;
        const was = read(j, ref), is = read(end, ref);
        const other = is !== undefined && !same(was, is);
        const right = gives(line, ref, j);
        if (right !== null || (READS.test(line) && has(line, ref.name))) {
          if (other || !condition(line, language)) return j; // "if (a > b) b = a;" may not have
          continue;
        }
        if (!other) continue;
        // Another call it made did it: a reference, or a variable of the code around.
        for (let k = end - 1; k > j; --k) if (frame[k] !== frame[j] && gives(code(k), ref, k) !== null) return k;
        if (!early || has(line, ref.name)) return j;
      }
      return -1;
    };
    const found = mine ? search(true) : -1;
    return found >= 0 || (mine && parametersOf(at).includes(ref.name)) ? found : search(false);
  };
  const parametersOf = (i: number) => parameters(result.code, called(i), language);

  // Another line that sets the same variable, but did not run in this call.
  const told = new Set<number>(); // each once
  const missed = (sets: (line: string) => boolean, from: number, to: number): string => {
    const ran = new Set<number>();
    let silent = "";
    for (let k = first[frame[to]]; k <= last[frame[to]]; ++k) if (frame[k] === frame[to]) ran.add(steps[k].line);
    for (let n = 1; n <= lines.length; ++n) {
      if ((ran.has(n) && !condition(lines[n - 1], language)) || told.has(n)) continue;
      if (n === steps[from].line || !sets(lines[n - 1])) continue;
      const c = tested(n, to, from);
      if (c && !c.went) return told.add(n), `Line ${n} did not run: ${c.text} is ${c.holds ? "true" : "not true"}.`;
      if (!ran.has(n)) silent ||= `Line ${n} did not run.`;
    }
    return silent;
  };

  const out: Cause[] = [];
  const seen = new Set<string>();
  const queue: { far: number; time: number; run: () => void }[] = [];
  let far = 0; // links from the output
  const add = (key: string, time: number, run: () => void) => {
    if (seen.has(key)) return;
    seen.add(key);
    queue.push({ far: far + 1, time, run });
  };
  const follow = (s: Source) => {
    if ("call" in s) return add(`call ${s.call}`, last[s.call], () => gaveBack(s.call));
    const j = maker(s.ref, s.at);
    if (j < 0) add(`${label(s.ref)} in ${frame[s.at]}`, first[frame[s.at]] - 0.5, () => cameIn(s.ref, s.at));
    else add(`${label(s.ref)} at ${j}`, j, () => made(s.ref, j, s.at));
  };
  // Calls of the answer's own functions that the line at `i` made.
  const calls = (i: number) => {
    const start = began(i), end = after(i);
    return first.flatMap((s, f) => (parent[f] === frame[i] && s > start && s <= end ? [f] : []));
  };
  const answerOf = (f: number) => (last[f] + 1 < steps.length ? parseValue(steps[last[f] + 1].returned ?? "") : undefined);

  // The values an expression at step `i` was made of. False if it is made of none: a constant.
  const from = (text: string, i: number, value: Value | undefined): boolean => {
    const chosen = deciding(text, i, value);
    let made = calls(i).filter((f) => new RegExp(`\\b${called(first[f])}\\s*\\(`).test(text));
    const results = made.map(answerOf);
    if (/\b(?:max|min)\s*\(/.test(text) && made.length > 1 && results.every((r) => typeof r === "number")) {
      const best = (/\bmax\s*\(/.test(text) ? Math.max : Math.min)(...(results as number[]));
      made = made.filter((_, k) => results[k] === best);
    }
    for (const call of made) follow({ call });
    const used = made.length ? [] : refs(chosen, i);
    for (const ref of used) follow({ ref, at: i });
    return used.length + made.length > 0;
  };
  const because = (text: string, i: number, value: Value | undefined) => {
    const w = value === undefined ? null : work(text, i);
    return w && !/^\w+$/.test(text) && same(w.value, value) && w.text.replace("−", "-") !== brief(w.value) && brief(w.value) ? `${w.text} = ${brief(w.value)}` : "";
  };
  // A constant is there because of the condition it is under.
  const led = (i: number): string => {
    const c = tested(steps[i].line, i);
    if (!c?.went) return "";
    for (const ref of refs(c.code, c.step)) follow({ ref, at: c.step });
    const empty = /^(?:not\s+|!\s*)(\w+)$/.exec(c.code), v = empty && values(c.step).get(empty[1]);
    if (empty && c.holds && v !== undefined) return `because ${empty[1]} is ${v === "" || (Array.isArray(v) && !v.length) ? "empty" : brief(v)}`;
    return `because ${c.text}${c.holds ? "" : " is not true"}`;
  };

  function made(ref: Ref, j: number, seenAt: number) {
    const line = code(j), name = label(ref), end = frame[j] === frame[seenAt] ? after(j) : j + 1;
    const value = read(end, ref);
    const cause: Cause = { step: end, line: steps[j].line, text: "", why: "", note: "" };
    const is = brief(value);
    if (/^\s*for\b/.test(line)) {
      const list = /(?:\bin|:|\brange)\s*&?\s*(?:mut\s+)?([A-Za-z_]\w*)\s*(?:\)|:|\{|$)/.exec(line)?.[1];
      if (!list || !Array.isArray(values(j).get(list)) || !is) return; // a counter
      out.push({ ...cause, text: `${name} is ${is}, a value of ${list}.` });
      return;
    }
    if (READS.test(line)) {
      out.push({ ...cause, text: is ? `${name} is ${is}, read from the input.` : `${name} is read from the input.` });
      return;
    }
    let right = gives(line, ref, j) ?? "", start = j;
    if (!is && /\b(?:[mc]|re)alloc\b|\bnew\b/.test(right)) return; // room for it, no value
    const own = (k: number) => refs(deciding(right, k, read(after(k), ref)), k);
    const self = (r: Ref) => label(r) === name;
    // The rounds of a loop in one: back to the one that began it, or that gave a "max" its value.
    const took: Value[] = value === undefined ? [] : [value];
    let kept = false;
    while (right && own(start).some(self)) {
      const p = maker(ref, start);
      if (p < 0 || steps[p].line !== steps[j].line || frame[p] !== frame[j]) { kept = same(read(start, ref), value); break; }
      const was = read(after(p), ref);
      if (was !== undefined && !same(was, took[0])) took.unshift(was);
      start = p;
    }
    const before = right && own(start).some(self) ? read(start, ref) : undefined;
    if (before !== undefined && !same(before, took[0])) took.unshift(before);
    const grew = took.length > 2;
    cause.text = !is ? `${name} changes here.`
      : grew ? `${name} goes ${(took.length > 6 ? [...took.slice(0, 3).map(brief), "…", ...took.slice(-2).map(brief)] : took.map(brief)).join(" → ")}.`
      : kept ? `${name} stays ${is}.` : right && !refs(right, j).length ? `${name} is set to ${is}.` : `${name} becomes ${is}.`;
    // A "max" that has kept its value since: the round in which it took it.
    const round = grew ? j : start;
    if (!grew && start !== j && !kept) cause.step = after(start);
    if (right && !grew) cause.why = because(right, round, read(after(round), ref));
    out.push(cause);
    const whole = right || line.replace(new RegExp(`\\b${ref.name}\\b`), "");
    if (kept || grew) {
      follow({ ref, at: start });
      for (const r of refs(right, round)) if (!self(r)) follow({ ref: r, at: round });
    } else if (!from(whole, round, value) && right) cause.why ||= led(round);
    if (!ref.path.length) cause.note = missed((l) => new RegExp(`(?:^|[^\\w.])${ref.name}\\s*(?:[-+*/]|:)?=(?!=)`).test(l) && !FUNCTION.test(l), j, seenAt);
  }

  // It was there when the call began: an argument.
  function cameIn(ref: Ref, at: number) {
    const f = frame[at], start = first[f], name = label(ref), is = brief(read(at, ref));
    const place = parametersOf(at).indexOf(ref.name), caller = parent[f];
    if (place < 0 || !is) return;
    if (caller < 0) {
      if (far > 1) return; // the input is on the page
      out.push({ step: start, line: 0, text: `${name} is ${is}, from the input${ref.path.length && steps[at].line ? ": no line changed it" : ""}.`, why: "", note: "" });
      return;
    }
    let c = start - 1;
    while (c >= 0 && frame[c] !== caller) --c;
    const m = c < 0 ? null : new RegExp(`\\b${called(at)}\\s*(?=\\()`).exec(code(c));
    const given = m && parts(upTo(code(c).slice(m.index + m[0].length), "(", ")"))[place];
    if (!given) return;
    const more = refs(given, c);
    if (more.length === 1 && more[0].name === ref.name && same(read(c, more[0]), read(at, { name: ref.name, path: [] }))) return follow({ ref: { ...more[0], path: [...more[0].path, ...ref.path] }, at: c }); // handed on
    out.push({ step: start, line: steps[c].line, text: `${name} is ${is}, handed to ${called(at)}.`, why: because(given, c, read(start, ref)), note: "" });
    for (const r of more) follow({ ref: r, at: c });
  }

  function gaveBack(f: number, value = answerOf(f), top = false) {
    let i = last[f];
    while (i >= first[f] && (frame[i] !== f || back(code(i)) === null)) --i;
    if (i < first[f]) return top ? inPlace(last[f]) : undefined;
    const text = back(code(i))!, is = brief(value);
    const name = called(i);
    const cause: Cause = { step: top ? Math.min(i + 1, steps.length - 1) : last[f] + 1, line: steps[i].line, text: `${name} gives back ${is || text}.`, why: because(text, i, value), note: "" };
    out.push(cause);
    const at = top ? differs() : null, used = refs(text, i);
    if (at && used.length === 1 && read(i, { ...used[0], path: [...used[0].path, ...at] }) !== undefined) follow({ ref: { ...used[0], path: [...used[0].path, ...at] }, at: i });
    else if (!from(text, i, value)) {
      cause.why = led(i);
      if (!cause.why) cause.note = missed((l) => back(l) !== null, first[f], i);
    }
  }

  // Where a list that came out wrong first differs from the right one.
  function differs(): number[] | null {
    let got = parseValue(check!.got?.trim() ?? ""), want = parseValue(check!.expected?.trim() ?? "");
    const path: number[] = [];
    while (Array.isArray(got) && Array.isArray(want)) {
      const a: Value[] = got, b: Value[] = want;
      const k = a.findIndex((v, i) => i < b.length && !same(v, b[i]));
      if (k < 0) break;
      path.push(k);
      [got, want] = [a[k], b[k]];
    }
    return path.length ? path : null;
  }
  // A function that gives nothing back: the list it was to change.
  function inPlace(i: number) {
    const got = parseValue(check!.got?.trim() ?? ""), at = differs();
    const name = parametersOf(i).find((p) => same(values(i).get(p), got));
    if (!name || !at) return;
    const want = at.reduce<Value | undefined>((v, k) => (Array.isArray(v) ? v[k] : undefined), parseValue(check!.expected!.trim()));
    const ref = { name, path: at };
    out.push({ step: i, line: 0, text: `${label(ref)} is ${brief(read(i, ref))} in the end, not ${brief(want)}.`, why: "", note: "" });
    follow({ ref, at: i });
  }

  // ── The start: what was printed, or given back ──
  if (result.stdin !== undefined) {
    const shown = Math.min(check.step ?? steps.length - 1, steps.length - 1), i = shown - 1;
    if (!steps[shown].stdout || i < 0) return [];
    const line = code(i), words = (t = "") => t.split(/\s+/).filter(Boolean);
    const got = words(check.got), want = words(check.expected), wrong = got.find((w, k) => w !== want[k]);
    const cause: Cause = { step: shown, line: steps[i].line, text: `Prints ${wrong ?? brief(steps[shown].stdout!.trim())}.`, why: "", note: "" };
    out.push(cause);
    const all = refs(line, i), value = parseValue(wrong ?? "");
    const guilty = all.filter((r) => value !== undefined && same(read(i, r), value));
    if (guilty.length) for (const ref of guilty) follow({ ref, at: i });
    else if (!from(line, i, undefined)) cause.why = led(i);
  } else {
    const end = Math.min(check.step ?? steps.length - 1, steps.length - 1);
    let f = frame[end];
    while (f >= 0 && parent[f] >= 0) f = parent[f];
    if (f < 0) return [];
    gaveBack(f, parseValue(check.got?.trim() ?? ""), true);
  }
  while (queue.length && out.length < MOST) {
    queue.sort((a, b) => a.far - b.far || b.time - a.time); // the nearest first
    const next = queue.shift()!;
    far = next.far;
    next.run();
  }
  const [end, ...rest] = out;
  // Nothing made it, as far as is known: another "return" may be the one that should have run.
  if (end && !rest.length && !end.why && !end.note && result.stdin === undefined) {
    const i = steps.findLastIndex((s, k) => s.line === end.line && frame[k] >= 0 && parent[frame[k]] < 0);
    if (i >= 0) end.note = missed((l) => back(l) !== null, first[frame[i]], i);
  }
  out.splice(0, out.length, ...(end ? [end] : []), ...rest.sort((a, b) => b.step - a.step));
  return out.length > 1 || out[0]?.why || out[0]?.note ? out : []; // the output alone is no news
}
