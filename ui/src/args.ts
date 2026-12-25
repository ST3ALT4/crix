// The arguments of the answer's functions, and the example input as one value
// for each: what a test case box needs. crix binds the inputs itself; see
// harness_generator.cpp, whose rules these follow.
import { parameterNames } from "./expr";

export interface Param { name: string; type: string; optional: boolean }
export interface Fn { name: string; params: Param[] }
export type Inputs = { name: string; value: string }[];

export const plain = (name: string) => name.toLowerCase().replaceAll("_", "");

// Comments and quoted texts replaced by spaces, so that nothing in them counts.
function blank(code: string, language: string): string {
  const quoted = /"""[\s\S]*?"""|'''[\s\S]*?'''|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])'/;
  const comment = language === "python" ? /#[^\n]*/ : /\/\/[^\n]*|\/\*[\s\S]*?\*\//;
  return code.replace(new RegExp(`${quoted.source}|${comment.source}`, "g"), (m) => m.replace(/[^\n]/g, " "));
}

// The place just after the bracket that closes the one at `open`.
function closeOf(s: string, open: number): number {
  const [a, b] = s[open] === "{" ? "{}" : "()";
  for (let i = open, depth = 0; i < s.length; ++i) {
    if (s[i] === a) ++depth;
    else if (s[i] === b && --depth === 0) return i + 1;
  }
  return s.length;
}

// Python: the end of the block whose first line starts at `from`.
function blockEnd(s: string, from: number): number {
  const indent = /^[ \t]*/.exec(s.slice(from))![0].length;
  let at = s.indexOf("\n", from);
  for (let depth = 0, i = from; at !== -1; at = s.indexOf("\n", at + 1)) {
    for (; i < at; ++i) depth += "([{".includes(s[i]) ? 1 : ")]}".includes(s[i]) ? -1 : 0;
    const next = /^([ \t]*)\S/.exec(s.slice(at + 1).split("\n", 1)[0]);
    if (depth <= 0 && next && next[1].length <= indent) return at + 1;
  }
  return s.length;
}

export function splitTop(list: string, signs: string): string[] {
  const parts = [""];
  let depth = 0, quote = "";
  for (let i = 0; i < list.length; ++i) {
    const c = list[i];
    if (quote) {
      if (c === "\\") { parts[parts.length - 1] += c + (list[++i] ?? ""); continue; }
      if (c === quote) quote = "";
    } else if (c === '"') quote = c;
    else if ("([{<".includes(c)) ++depth;
    else if (")]}>".includes(c)) --depth;
    if (!quote && depth <= 0 && signs.includes(c)) parts.push("");
    else parts[parts.length - 1] += c;
  }
  return parts;
}

function parameters(list: string, language: string): Param[] {
  const out: Param[] = [];
  for (const text of splitTop(list.replace(/\s+/g, " "), ",").map((p) => p.trim())) {
    const name = parameterNames(text, language)[0];
    if (!name) continue;
    const written = text.replace(/=.*$/, "");
    let type = language === "python" || language === "rust" ? /:(.*)$/.exec(written)?.[1] ?? ""
      : language === "go" ? written.replace(/^\w+/, "")
      : written.replace(new RegExp(`\\b${name}\\b`), "").replace(/\bconst\b|\bstd::|\bstruct\b|&/g, "").replace(/\s+(?=[*[>])/g, "");
    type = type.trim();
    out.push({ name, type, optional: written !== text });
  }
  // Go: in "a, b int" the type stands behind the last name.
  if (language === "go") for (let i = out.length - 2; i >= 0; --i) out[i].type ||= out[i + 1].type;
  return out;
}

const NOT_NAMES = /^(?:if|for|while|switch|return|sizeof|catch|main|new|ListNode|TreeNode|Node|__\w+__)$/;
const HEADS: Record<string, string> = {
  python: "\\bdef\\s+(\\w+)\\s*", go: "\\bfunc\\s+(\\w+)\\s*", rust: "\\bfn\\s+(\\w+)\\s*(?:<[^(]*>\\s*)?",
  c: "[\\w>*&\\]][\\s*&]+(\\w+)\\s*",
};

// The functions LeetCode could call: those of its Solution, or the outermost ones.
// The one it most likely calls comes first.
export function functions(code: string, language: string, given: Inputs = []): Fn[] {
  const s = blank(code, language);
  const python = language === "python";
  let from = 0, to = s.length, open = true;
  const solution = language === "c" || language === "go" ? null
    : (language === "rust" ? /\bimpl\s+Solution\s*(?=\{)/ : python ? /^class\s+Solution\b/m : /\b(class|struct)\s+Solution\b[^;{]*(?=\{)/).exec(s);
  if (solution) {
    from = solution.index + solution[0].length;
    to = python ? blockEnd(s, solution.index) : closeOf(s, from);
    open = solution[1] !== "class";
  }
  const found: (Fn & { body: string; pub: boolean; indent: number })[] = [];
  const heads = new RegExp(`${HEADS[language] ?? HEADS.c}(?=\\()`, "g");
  heads.lastIndex = from;
  for (let m; (m = heads.exec(s)) && m.index < to; ) {
    const list = m.index + m[0].length, after = closeOf(s, list);
    const line = s.lastIndexOf("\n", m.index) + 1;
    if (NOT_NAMES.test(m[1]) || /\b(?:return|else|new)\s+$/.test(s.slice(line, list - m[1].length))) continue;
    const before = s.slice(from, m.index + 1);
    if (python) {
      const indent = m.index - line;
      if (!solution && indent) continue;
      found.push({ name: m[1], params: parameters(code.slice(list + 1, after - 1), language), body: s.slice(after, blockEnd(s, line)), pub: true, indent });
      continue;
    }
    if ((before.split("{").length - before.split("}").length) !== (solution ? 1 : 0)) continue;
    const start = /^[^;{}]*\{/.exec(s.slice(after));
    if (!start) continue; // a declaration, or a call
    const label = [...before.matchAll(/\b(public|private|protected)\s*:/g)].at(-1)?.[1];
    const pub = language === "rust" ? /\bpub\s+$/.test(before.slice(0, -1)) : label ? label === "public" : open;
    const end = closeOf(s, after + start[0].length - 1);
    found.push({ name: m[1], params: parameters(code.slice(list + 1, after - 1), language), body: s.slice(after, end), pub, indent: 0 });
    heads.lastIndex = end;
  }
  const indent = Math.min(...found.map((f) => f.indent));
  const pubs = language !== "rust" || found.some((f) => f.pub);
  const list = found.filter((f) => f.indent === indent && (f.pub || !pubs || (language !== "rust" && !solution)));
  const names = new Set(given.map((g) => plain(g.name)));
  const rank = (f: (typeof found)[0]) => {
    const helper = list.some((o) => o.name !== f.name && new RegExp(`\\b${f.name}\\b`).test(o.body));
    const known = f.params.filter((p) => names.has(plain(p.name))).length;
    return (helper ? 0 : 1000) + 2 * known - (f.params.length - known);
  };
  return list.map((f, i) => ({ f, i, r: rank(f) })).sort((a, b) => b.r - a.r || b.i - a.i)
    .map(({ f }) => ({ name: f.name, params: f.params }));
}

// The arguments the reader gives. C also takes sizes, which crix fills in, and
// a linked list may have a "pos", which is no parameter.
export function asked(fn: Fn, language: string, given: Inputs): Param[] {
  const has = (name: string) => given.some((g) => plain(g.name) === plain(name));
  const sized = (p: Param) => /^return/i.test(p.name)
    || fn.params.some((o) => o !== p && new RegExp(`^${plain(o.name)}(?:row|col|column)?sizes?$`).test(plain(p.name)));
  const params = fn.params.filter((p) => language !== "c" || has(p.name) || !sized(p));
  const pos = !has("pos") && !/cycle/i.test(fn.name) ? []
    : fn.params.some((p) => /ListNode/.test(p.type)) && !fn.params.some((p) => plain(p.name) === "pos") ? [{ name: "pos", type: "where the last node leads back to", optional: true }] : [];
  return [...params, ...pos];
}

// "nums = [2,7], target = 9", or one on each line.
export function splitInputs(text: string): Inputs {
  const out: Inputs = [];
  for (const part of splitTop(text.replace(/^\s*input\s*:/i, ""), ",\n")) {
    const m = /^\s*(\w+)\s*=([\s\S]*)$/.exec(part);
    if (m) out.push({ name: m[1], value: m[2].trim() });
    else if (part.trim() && out.length) out[out.length - 1].value += `, ${part.trim()}`;
  }
  return out;
}

// The value of each argument: by name, and the rest in order when as many are left of both.
export function fill(params: Param[], given: Inputs): string[] {
  const left = [...given];
  const values = params.map((p) => {
    const i = left.findIndex((g) => plain(g.name) === plain(p.name));
    return i < 0 ? undefined : left.splice(i, 1)[0].value;
  });
  const gaps = params.filter((p, i) => values[i] === undefined && !p.optional).length;
  const inOrder = left.length > 0 && gaps === left.length;
  return values.map((v, i) => v ?? (inOrder && !params[i].optional ? left.shift()!.value : ""));
}

// What a pasted text puts into the boxes, from box `at` on; null when it is only one value.
export function pasted(text: string, params: Param[], values: string[], at: number): string[] | null {
  const clean = text.replace(/^\s*(?:Output|Explanation)\s*:[\s\S]*/im, "").replace(/\r/g, "").trim();
  if (/^(?:input\s*:\s*)?\w+\s*=/i.test(clean)) {
    const given = splitInputs(clean);
    const filled = fill(params, given);
    if (!filled.some(Boolean)) return given.length === 1 ? values.map((v, i) => (i === at ? given[0].value : v)) : null;
    return filled.map((v, i) => v || values[i]);
  }
  // LeetCode's own box: a line for each argument, several test cases below each other.
  const lines = splitTop(clean, "\n").map((l) => l.trim()).filter(Boolean);
  if (lines.length < 2) return null;
  const from = lines.length >= params.filter((p) => !p.optional).length ? 0 : at;
  return values.map((v, i) => lines[i - from] ?? v);
}

// A value as crix reads it: a text may be typed without its quotes.
export function written(value: string, type: string): string {
  const v = value.trim();
  if (!v || /^"/.test(v)) return v;
  if (!/^(?:string|str|String|char|char\*|byte|character|Optional\[str\])$/.test(type)) return v;
  return JSON.stringify(/^'.*'$/.test(v) ? v.slice(1, -1) : v);
}

export const joined = (params: Param[], values: string[]) =>
  params.flatMap((p, i) => (values[i]?.trim() ? [`${p.name} = ${written(values[i], p.type)}`] : [])).join(", ");
