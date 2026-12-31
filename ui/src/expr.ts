// Reads simple expressions of the answer's code (C, C++, Python, Rust, Go) and
// works them out with a step's values: "nums[mid] < target" -> "5 < 9", true.
// Anything it does not fully understand gives null: no explanation is better
// than a wrong one.

export type Value = number | string | boolean | null | Value[] | { [field: string]: Value };
interface Worked {
  text: string; // with values in place of names
  value: Value;
  // Of several conditions joined by "and" / "or": how many, and the one that decided it.
  code?: string; // of one comparison
  parts?: number;
  deciding?: { text: string; code: string };
  checks?: Check[]; // those that were looked at: the rest is skipped once it is decided
  joins?: string; // "and", "or", or "mixed"
  type?: string; // of the variable it comes from, for C's rules about numbers
}
export interface Check { code: string; text: string; yes: boolean }
// A call of one of the answer's own functions: what it gave back, if known.
export type Calls = (name: string) => Value | undefined;

const ESCAPES: Record<string, string> = { n: "\n", t: "\t", r: "\r", a: "\x07", b: "\b", f: "\f", v: "\v" };
const NULLS = /^(None|nullptr|NULL|nil|null|0x0+)$/;

// A value as the debugger shows it. undefined = not understood.
export function parseValue(text: string): Value | undefined {
  let i = 0;
  const skip = () => { while (text[i] === " ") ++i; };
  const read = (): Value | undefined => {
    skip();
    const c = text[i];
    if (c === "[" || c === "{") {
      const close = c === "[" ? "]" : "}";
      const list: Value[] = [];
      const fields: { [f: string]: Value } = {};
      let named = false;
      ++i;
      for (skip(); text[i] !== close; skip()) {
        if (i >= text.length) return undefined;
        const name = c === "{" ? /^(\*?[A-Za-z_]\w*): /.exec(text.slice(i, i + 80)) : null;
        if (name) i += name[0].length;
        const v = read();
        if (v === undefined) return undefined;
        if (name) { fields[name[1]] = v; named = true; } else list.push(v);
        skip();
        if (text[i] === ",") ++i;
        else if (text[i] !== close) return undefined;
      }
      ++i;
      return named ? fields : list;
    }
    if (c === '"' || c === "'") {
      let out = "";
      for (++i; text[i] !== c; ++i) {
        if (i >= text.length) return undefined;
        if (text[i] !== "\\") { out += text[i]; continue; }
        const code = /^(?:x([0-9a-fA-F]{2})|u([0-9a-fA-F]{4})|([0-7]{1,3}))/.exec(text.slice(++i, i + 5));
        if (code) i += code[0].length - 1;
        out += code ? String.fromCharCode(parseInt(code[1] ?? code[2] ?? code[3], code[3] ? 8 : 16)) : ESCAPES[text[i]] ?? text[i];
      }
      ++i;
      return out;
    }
    const word = /^[^\s,\]}]+/.exec(text.slice(i))?.[0];
    if (!word) return undefined;
    i += word.length;
    if (NULLS.test(word)) return null;
    if (/^(true|True)$/.test(word)) return true;
    if (/^(false|False)$/.test(word)) return false;
    if (!/^-?\d+(\.\d+)?$/.test(word)) return undefined;
    const n = Number(word);
    return word.includes(".") || Number.isSafeInteger(n) ? n : undefined; // larger ones would be rounded
  };
  const v = read();
  skip();
  return i === text.length ? v : undefined;
}

export function show(v: Value): string {
  if (v === null) return "null";
  if (typeof v === "string") {
    const text = v.replace(/[\0\n\t\r]/g, (c) => ({ "\0": "\\0", "\n": "\\n", "\t": "\\t", "\r": "\\r" })[c]!);
    return v.length === 1 ? `'${text}'` : `"${text}"`;
  }
  if (typeof v === "boolean") return v ? "true" : "false";
  return typeof v === "number" ? String(v) : "";
}

class Unknown extends Error {}
const fail = (): never => { throw new Unknown(); };

const TOKEN = /\s*(->|<=|>=|==|!=|&&|\|\||\/\/|::|[A-Za-z_]\w*|\d+(?:\.\d+|[lL]{1,2}\b)?|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|[-+*/%<>()[\].,!&])/y;

function tokens(code: string): string[] {
  const out: string[] = [];
  TOKEN.lastIndex = 0;
  const text = code.trim();
  while (TOKEN.lastIndex < text.length) {
    const m = TOKEN.exec(text);
    if (!m) return fail();
    out.push(m[1]);
  }
  return out;
}

const written = (t: string[]) =>
  t.join(" ").replace(/ ?(\.|->|::) ?/g, "$1").replace(/ ?([()[\]]) ?/g, "$1").replace(/ ,/g, ",").replace(/([)\]\w])(==|!=|<=|>=|<|>|in |not )/g, "$1 $2");
// Only Python's empty texts and lists are false; in C the character '\0' is.
export const isTrue = (v: Value, language: string) =>
  language === "python" ? (Array.isArray(v) ? v.length > 0 : !!v) : typeof v === "string" ? v !== "\0" : Array.isArray(v) || !!v;
const same = (a: Value, b: Value): boolean =>
  (typeof a === "object" && a !== null) || (typeof b === "object" && b !== null)
    ? (a === null || b === null ? false : fail()) : a === b;

export function workOut(code: string, vars: Map<string, Value>, language: string, calls?: Calls, types?: Map<string, string>): Worked | null {
  try {
    const truthy = (v: Value) => isTrue(v, language);
    const cLike = language === "c" || language === "cpp";
    // C and C++ turn negative numbers into huge ones next to an unsigned one, and
    // 32 bits overflow: where that could happen, no answer is given.
    const isUnsigned = (w: Worked) => cLike && /unsigned|size_t|uint/.test(w.type ?? "");
    const isReal = (w: Worked) => /double|float|f64|f32/.test(w.type ?? "") || (typeof w.value === "number" && !Number.isInteger(w.value));
    const mixes = (a: Worked, b: Worked) =>
      (isUnsigned(a) || isUnsigned(b)) && [a, b].some((w) => typeof w.value === "number" && w.value < 0) && !isReal(a) && !isReal(b);
    const number = (value: number, a: Worked, b: Worked): Pick<Worked, "value" | "type"> => {
      const type = [a, b].map((w) => w.type ?? "").filter(Boolean).join(" ");
      if (isReal(a) || isReal(b)) return { value, type: type || "double" };
      const wide = language === "python" || language === "go" || /long|64|size/.test(type);
      if (!Number.isSafeInteger(value) || (!wide && (value > 2147483647 || value < -2147483648))) fail();
      if (value < 0 && (isUnsigned(a) || isUnsigned(b))) fail();
      return { value, type };
    };
    const t = tokens(code);
    let i = 0;
    const eat = (...any: string[]) => (any.includes(t[i]) ? t[i++] : undefined);
    const need = (s: string) => { if (t[i++] !== s) fail(); };
    const num = (v: Value): number => (typeof v === "number" ? v : typeof v === "string" && v.length === 1 && language !== "python" ? v.charCodeAt(0) : fail());

    const joined = (a: Worked, b: Worked, word: string, value: boolean, decides: boolean): Worked => {
      const checks = (w: Worked) => w.checks ?? [{ code: w.code ?? w.text, text: w.text, yes: truthy(w.value) }];
      const by = [a, b].find((x) => truthy(x.value) === decides);
      return { text: `${a.text} ${word} ${b.text}`, value, parts: (a.parts ?? 1) + (b.parts ?? 1), joins: [a, b].every((w) => (w.joins ?? word) === word) ? word : "mixed", deciding: by && (by.deciding ?? { text: by.text, code: by.code ?? "" }),
        checks: truthy(a.value) === decides ? checks(a) : [...checks(a), ...checks(b)] };
    };
    // Past what an "and" or "or" does not look at once it is decided.
    const skipTo = (...ends: string[]): string => {
      const from = i;
      for (let depth = 0; i < t.length; ++i) {
        if (!depth && ([")", "]", ",", "if", "else"].includes(t[i]) || ends.includes(t[i]))) break;
        if (t[i] === "(" || t[i] === "[") ++depth;
        else if (t[i] === ")" || t[i] === "]") --depth;
      }
      if (i === from) fail();
      return written(t.slice(from, i));
    };
    const decided = (a: Worked, word: string, rest: string): Worked => ({
      ...a, text: `${a.text} ${word} ${rest}`, parts: (a.parts ?? 1) + 1, joins: (a.joins ?? word) === word ? word : "mixed",
      deciding: a.deciding ?? { text: a.text, code: a.code ?? "" }, checks: a.checks ?? [{ code: a.code ?? a.text, text: a.text, yes: truthy(a.value) }],
    });
    const or = (): Worked => {
      let a = and();
      while (eat("||", "or")) {
        if (truthy(a.value)) { a = decided(a, "or", skipTo("||", "or")); continue; }
        const b = and();
        a = joined(a, b, "or", truthy(a.value) || truthy(b.value), true);
      }
      return a;
    };
    const and = (): Worked => {
      let a = not();
      while (eat("&&", "and")) {
        if (!truthy(a.value)) { a = decided(a, "and", skipTo("&&", "and", "||", "or")); continue; }
        const b = not();
        a = joined(a, b, "and", truthy(a.value) && truthy(b.value), false);
      }
      return a;
    };
    const not = (): Worked => {
      const from = i;
      if (!eat("not")) return compare();
      const a = not();
      return { text: `not ${a.text}`, value: !truthy(a.value), code: written(t.slice(from, i)) };
    };
    const compare = (): Worked => {
      const from = i;
      let left = sum();
      let text = left.text, value: Value = left.value, first = true;
      for (;;) {
        let op = eat("<", ">", "<=", ">=", "==", "!=", "in", "is", "not");
        if (!op) return first ? { ...left, code: left.code ?? written(t.slice(from, i)) } : { text, value, code: written(t.slice(from, i)) };
        if (op === "not") { need("in"); op = "not in"; }
        if (op === "is") op = eat("not") ? "!=" : "==";
        const right = sum();
        const a = left.value, b = right.value;
        if (mixes(left, right)) fail();
        let r: boolean;
        if (op === "in" || op === "not in") {
          const has = Array.isArray(b) ? b.some((x) => same(x, a)) : typeof b === "string" && typeof a === "string" ? b.includes(a) : fail();
          r = has === (op === "in");
        } else if (op === "==" || op === "!=") r = same(a, b) === (op === "==");
        else {
          const [x, y] = typeof a === "string" && typeof b === "string" ? [a, b] : [num(a), num(b)];
          r = op === "<" ? x < y : op === ">" ? x > y : op === "<=" ? x <= y : x >= y;
        }
        const sign = op === "==" ? "=" : op === "!=" ? "≠" : op === "<=" ? "≤" : op === ">=" ? "≥" : op;
        text += ` ${sign} ${right.text}`;
        value = first ? r : truthy(value) && r; // a < b < c
        first = false;
        left = right;
      }
    };
    const sum = (): Worked => {
      let a = product();
      for (let op; (op = eat("+", "-")); ) {
        const b = product();
        const strings = op === "+" && typeof a.value === "string" && typeof b.value === "string";
        const text = `${a.text} ${op === "-" ? "−" : op} ${b.text}`;
        if (!strings && mixes(a, b)) fail();
        a = strings ? { text, value: (a.value as string) + b.value } : { text, ...number(op === "+" ? num(a.value) + num(b.value) : num(a.value) - num(b.value), a, b) };
      }
      return a;
    };
    const product = (): Worked => {
      let a = unary();
      for (let op; (op = eat("*", "/", "//", "%")); ) {
        const b = unary();
        const x = num(a.value), y = num(b.value);
        if (op !== "*" && y === 0) fail();
        const value = op === "*" ? x * y
          : op === "%" ? (language === "python" ? ((x % y) + y) % y : x % y)
          : op === "//" ? Math.floor(x / y)
          : language === "python" || isReal(a) || isReal(b) ? x / y : Math.trunc(x / y);
        if (mixes(a, b)) fail();
        a = { text: `${a.text} ${op === "*" ? "×" : op === "//" ? "/" : op} ${b.text}`,
              ...(language === "python" && op === "/" ? { value, type: "double" } : number(value, a, b)) };
      }
      return a;
    };
    const unary = (): Worked => {
      if (eat("!")) {
        const a = unary();
        return { text: `not ${a.text}`, value: !truthy(a.value) };
      }
      if (eat("-")) {
        const a = unary();
        if (isUnsigned(a) && a.value !== 0) fail();
        return { text: `−${a.text}`, value: -num(a.value), type: a.type };
      }
      if (eat("&")) return unary(); // Rust: &x is x here
      if (eat("*")) return language === "rust" ? unary() : fail();
      return postfix();
    };
    const plain = (value: Value, text = show(value)): Worked => ({ value, text });
    // Lists and nodes keep their name in the text.
    const part = (value: Value, name: string) => plain(value, typeof value === "object" && value !== null ? name : show(value));
    const args = (): Worked[] => {
      const out: Worked[] = [];
      if (eat(")")) return out;
      do out.push(or()); while (eat(","));
      need(")");
      return out;
    };
    const size = (v: Value): Worked => ({ ...plain(Array.isArray(v) || typeof v === "string" ? v.length : fail()), type: "size_t" });
    // Skips "(...)" whose arguments do not matter.
    const skipCall = () => {
      for (let depth = 1; depth; ) {
        const s = t[i++] ?? fail();
        if (s === "(") ++depth;
        else if (s === ")") --depth;
      }
    };
    const postfix = (): Worked => {
      let a = atom();
      for (;;) {
        if (eat("[")) {
          const k = or();
          need("]");
          const at = k.value;
          let v: Value | undefined;
          if ((Array.isArray(a.value) || typeof a.value === "string") && typeof at === "number")
            v = a.value[at < 0 && language === "python" ? at + a.value.length : at];
          if (cLike && typeof a.value === "string" && at === a.value.length) v = "\0"; // what ends a text
          a = { ...part(v === undefined ? fail() : v, `${a.text}[${k.text}]`), type: a.type };
        } else if (eat(".", "->")) {
          const name = t[i++] ?? fail();
          if (eat("(")) {
            if (!eat(")")) fail();
            if (name === "size" || name === "length" || name === "len") a = size(a.value);
            else if (name === "empty" || name === "is_empty") a = plain(size(a.value).value === 0);
            else if (Array.isArray(a.value) && a.value.length && (name === "back" || name === "front"))
              a = plain(a.value[name === "back" ? a.value.length - 1 : 0]);
            else fail();
          } else if (a.value && typeof a.value === "object" && !Array.isArray(a.value) && name in a.value) a = part(a.value[name], `${a.text}.${name}`);
          else fail();
        } else if (language === "rust" && eat("as")) {
          ++i; // the type
        } else return a;
      }
    };
    const atom = (): Worked => {
      const s = t[i++] ?? fail();
      if (s === "(") {
        const a = or();
        need(")");
        return { value: a.value, text: /[ ]/.test(a.text) ? `(${a.text})` : a.text };
      }
      if (/^\d/.test(s)) return { ...plain(parseFloat(s)), type: s.includes(".") ? "double" : /l$/i.test(s) ? "long long" : undefined };
      if (/^["']/.test(s)) return plain(parseValue(s) ?? fail());
      if (!/^[A-Za-z_]/.test(s)) return fail();
      if (NULLS.test(s)) return plain(null);
      if (/^(true|True|false|False)$/.test(s)) return plain(s[0].toLowerCase() === "t");
      let name = s;
      while ((t[i] === "::" || ((name === "self" || name === "this" || name === "std" || name === "Self") && (t[i] === "." || t[i] === "->"))) && t[i + 1]) {
        name = t[i + 1];
        i += 2;
      }
      if (eat("(")) {
        const mine = calls?.(name);
        if (mine !== undefined) {
          skipCall();
          return plain(mine);
        }
        const a = args();
        if (name === "len" && a.length === 1) return size(a[0].value);
        if (name === "abs" && a.length === 1) return { ...plain(Math.abs(num(a[0].value))), type: a[0].type };
        if ((name === "max" || name === "min") && a.length >= 2) {
          const all = a.map((x) => num(x.value));
          return { type: a.map((x) => x.type ?? "").join(" ").trim(), text: `${name}(${a.map((x) => x.text).join(", ")})`,
                   value: name === "max" ? Math.max(...all) : Math.min(...all) };
        }
        return fail();
      }
      return vars.has(name) ? { ...part(vars.get(name)!, name), type: types?.get(name) } : fail();
    };
    const result = or();
    return i === t.length ? result : null;
  } catch (e) {
    if (e instanceof Unknown) return null;
    throw e;
  }
}

// ── Lines of code ───────────────────────────────────────────────────────────

export const upTo = (text: string, open: string, close: string) => {
  let depth = 0;
  for (let i = 0; i < text.length; ++i) {
    const quoted = /^(?:'(?:\\.|[^\\'])'|"(?:\\.|[^"\\])*")/.exec(text.slice(i))?.[0]; // ')' closes nothing
    if (quoted) i += quoted.length - 1;
    else if (text[i] === open) ++depth;
    else if (text[i] === close && --depth === 0) return text.slice(1, i);
  }
  return "";
};

// Without the comment at the end of a line. "//" divides in Python.
export function uncommented(line: string, language: string): string {
  const mark = language === "python" ? "#" : "//";
  for (let i = 0; i < line.length; ++i) {
    const quoted = /^(?:'(?:\\.|[^\\'])*'|"(?:\\.|[^"\\])*")/.exec(line.slice(i))?.[0];
    if (quoted) i += quoted.length - 1;
    else if (line.startsWith(mark, i)) return line.slice(0, i).trimEnd();
  }
  return line.trimEnd();
}

// Whether a condition held, told by the line that ran after it, in the same call.
// null = the lines cannot tell. `worth` works an expression out, before or after.
export function wentIn(lines: string[], from: number, to: number, language: string, worth: (code: string, after: boolean) => Value | undefined): boolean | null {
  const at = (n: number) => uncommented(lines[n - 1] ?? "", language);
  const c = condition(at(from), language);
  if (!c || from === to) return null;
  const nextCode = (n: number) => { do ++n; while (n <= lines.length && !at(n).trim()); return n; };
  const indent = (n: number) => /^\s*/.exec(at(n))![0].length;
  const line = at(from);
  let rest = line.slice(line.indexOf(c.code) + c.code.length).replace(language === "python" ? /^\s*\)*\s*:/ : /^\s*\)?/, "").trim();
  let end: number; // the first line after the body
  if (language === "python") {
    if (!rest) {
      for (end = nextCode(from); end <= lines.length && indent(end) > indent(from); ) end = nextCode(end);
      return to > from && to < end;
    }
  } else {
    let open = from;
    if (!rest) { open = nextCode(from); rest = at(open).trim(); if (!rest.startsWith("{")) return to >= open && to < nextCode(open); }
    if (rest.startsWith("{")) {
      let depth = 0;
      end = 0;
      for (let n = open, text = rest; n <= lines.length && !end; text = at(++n))
        for (const b of text.replace(/'(?:\\.|[^\\'])'|"(?:\\.|[^"\\])*"/g, "").match(/[{}]/g) ?? [])
          if ((depth += b === "{" ? 1 : -1) === 0) { end = n; break; }
      if (!end) return null;
      if (end > open) return to > from && to < end;
    }
  }
  // The body is on the line itself.
  const after = nextCode(from);
  if (c.kind === "if" && /^\{?\s*(return|break|continue)\b/.test(rest)) return to !== after ? true : /^\}\s*;?$/.test(at(after).trim()) ? null : false;
  const set = /^\{?\s*(\w+)\s*=\s*([^=;][^;]*);?\s*\}?$/.exec(rest);
  if (!set) return null;
  const old = worth(set[1], false), wanted = worth(set[2], false), now = worth(set[1], true);
  if (wanted === undefined || now === undefined || typeof wanted === "object" || old === wanted) return null;
  return now === wanted ? true : now === old ? false : null;
}

// The condition an "if" or "while" line tests.
export function condition(line: string, language: string): { kind: "if" | "while"; code: string } | null {
  const m = /^\s*(?:\}\s*)?(?:else\s+)?(if|elif|while)\b\s*(.*)$/.exec(line);
  if (!m) return null;
  const rest = m[2];
  const code = language === "c" || language === "cpp" ? upTo(rest, "(", ")")
    : language === "python" ? /^(.*?):(?:\s|$)/.exec(rest)?.[1] ?? ""
    : /^(.*?)\s*\{/.exec(rest)?.[1] ?? "";
  if (!code || /(^|[^=!<>])=([^=]|$)/.test(code)) return null; // "if let", assignments
  return { kind: m[1] === "while" ? "while" : "if", code: code.trim() };
}

// The right side of "name = ..." on a line, or of "name[...] = ..." and "name += ...".
export function assigned(line: string, name: string, language: string): string | null {
  const m = new RegExp(`(?:^|[^\\w.])${name}((?:\\[[^=]*\\])?)\\s*(?::=|([-+*/])?=(?!=))\\s*(.+?);?\\s*$`).exec(uncommented(line, language));
  if (!m || m[3].includes(";")) return null;
  if (language === "python" && m[2] === "/") return null; // "a //= b"
  return m[2] ? `${name}${m[1]} ${m[2]} (${m[3]})` : m[3];
}

export function returned(line: string, language: string): string | null {
  return /(?:^|[\s:){])return\s+(.+?)(?:;[\s}]*)?\s*$/.exec(uncommented(line, language))?.[1] ?? null;
}

// Parameter names of the answer's functions.
export function parameters(code: string, name: string, language: string): string[] {
  const before = language === "python" ? "def\\s+" : language === "rust" ? "fn\\s+" : language === "go" ? "func\\s+(?:\\([^)]*\\)\\s*)?" : "[\\w>*&]\\s*[\\s*&]";
  const at = new RegExp(`${before}${name}\\s*(?=\\()`).exec(code);
  const lambda = at ? null : new RegExp(`\\b${name}\\s*=\\s*\\[[^\\]]*\\]\\s*(?=\\()`).exec(code);
  const m = at ?? lambda;
  if (!m) return [];
  return parameterNames(upTo(code.slice(m.index + m[0].length), "(", ")"), language);
}

export function parameterNames(list: string, language: string): string[] {
  const parts: string[] = [];
  let depth = 0, from = 0;
  for (let i = 0; i <= list.length; ++i) {
    if ("([{<".includes(list[i] ?? " ")) ++depth;
    else if (")]}>".includes(list[i] ?? " ")) --depth;
    if (i === list.length || (list[i] === "," && depth === 0)) { parts.push(list.slice(from, i).trim()); from = i + 1; }
  }
  return parts.map((p) => {
    if (language === "python" || language === "rust") return /^(?:mut\s+)?&?(?:mut\s+)?(\w+)/.exec(p)?.[1] ?? "";
    if (language === "go") return /^\w+/.exec(p)?.[0] ?? "";
    return /(\w+)\s*(?:\[[^\]]*\]\s*)*$/.exec(p.replace(/=.*$/, "").trim())?.[1] ?? "";
  }).filter((p) => p && p !== "self" && p !== "void");
}
