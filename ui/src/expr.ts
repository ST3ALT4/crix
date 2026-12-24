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
}
export interface Check { code: string; text: string; yes: boolean }
// A call of one of the answer's own functions: what it gave back, if known.
export type Calls = (name: string) => Value | undefined;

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
        if (text[i] === "\\") ++i;
        out += text[i];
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
    return /^-?\d+(\.\d+)?$/.test(word) ? Number(word) : undefined;
  };
  const v = read();
  skip();
  return i === text.length ? v : undefined;
}

export function show(v: Value): string {
  if (v === null) return "null";
  if (typeof v === "string") return v.length === 1 ? `'${v}'` : `"${v}"`;
  if (typeof v === "boolean") return v ? "true" : "false";
  return typeof v === "number" ? String(v) : "";
}

class Unknown extends Error {}
const fail = (): never => { throw new Unknown(); };

const TOKEN = /\s*(->|<=|>=|==|!=|&&|\|\||\/\/|::|[A-Za-z_]\w*|\d+(?:\.\d+)?|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|[-+*/%<>()[\].,!&])/y;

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
const truthy = (v: Value) => (Array.isArray(v) ? v.length > 0 : !!v);
const same = (a: Value, b: Value): boolean =>
  (typeof a === "object" && a !== null) || (typeof b === "object" && b !== null)
    ? (a === null || b === null ? false : fail()) : a === b;

export function workOut(code: string, vars: Map<string, Value>, language: string, calls?: Calls): Worked | null {
  try {
    const t = tokens(code);
    let i = 0;
    const eat = (...any: string[]) => (any.includes(t[i]) ? t[i++] : undefined);
    const need = (s: string) => { if (t[i++] !== s) fail(); };
    const num = (v: Value): number => (typeof v === "number" ? v : typeof v === "string" && v.length === 1 && language !== "python" ? v.charCodeAt(0) : fail());

    const joined = (a: Worked, b: Worked, word: string, value: boolean, decides: boolean): Worked => {
      const checks = (w: Worked) => w.checks ?? [{ code: w.code ?? w.text, text: w.text, yes: truthy(w.value) }];
      const by = [a, b].find((x) => truthy(x.value) === decides);
      return { text: `${a.text} ${word} ${b.text}`, value, parts: (a.parts ?? 1) + (b.parts ?? 1), deciding: by && (by.deciding ?? { text: by.text, code: by.code ?? "" }),
        checks: truthy(a.value) === decides ? checks(a) : [...checks(a), ...checks(b)] };
    };
    const or = (): Worked => {
      let a = and();
      while (eat("||", "or")) {
        const b = and();
        a = joined(a, b, "or", truthy(a.value) || truthy(b.value), true);
      }
      return a;
    };
    const and = (): Worked => {
      let a = not();
      while (eat("&&", "and")) {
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
        a = { text: `${a.text} ${op === "-" ? "−" : op} ${b.text}`,
              value: strings ? (a.value as string) + b.value : op === "+" ? num(a.value) + num(b.value) : num(a.value) - num(b.value) };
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
          : language === "python" || !Number.isInteger(x) || !Number.isInteger(y) ? x / y : Math.trunc(x / y);
        a = { text: `${a.text} ${op === "*" ? "×" : op === "//" ? "/" : op} ${b.text}`, value };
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
        return { text: `−${a.text}`, value: -num(a.value) };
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
    const size = (v: Value): Worked => plain(Array.isArray(v) || typeof v === "string" ? v.length : fail());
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
          a = part(v === undefined ? fail() : v, `${a.text}[${k.text}]`);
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
      if (/^\d/.test(s)) return plain(Number(s));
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
        if (name === "abs" && a.length === 1) return plain(Math.abs(num(a[0].value)));
        if ((name === "max" || name === "min") && a.length >= 2) {
          const all = a.map((x) => num(x.value));
          return { text: `${name}(${a.map((x) => x.text).join(", ")})`,
                   value: name === "max" ? Math.max(...all) : Math.min(...all) };
        }
        return fail();
      }
      return vars.has(name) ? part(vars.get(name)!, name) : fail();
    };
    const result = or();
    return i === t.length ? result : null;
  } catch (e) {
    if (e instanceof Unknown) return null;
    throw e;
  }
}

// ── Lines of code ───────────────────────────────────────────────────────────

const upTo = (text: string, open: string, close: string) => {
  let depth = 0;
  for (let i = 0; i < text.length; ++i) {
    const quoted = /^(?:'(?:\\.|[^\\'])'|"(?:\\.|[^"\\])*")/.exec(text.slice(i))?.[0]; // ')' closes nothing
    if (quoted) i += quoted.length - 1;
    else if (text[i] === open) ++depth;
    else if (text[i] === close && --depth === 0) return text.slice(1, i);
  }
  return "";
};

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
export function assigned(line: string, name: string): string | null {
  const m = new RegExp(`(?:^|[^\\w.])${name}((?:\\[[^=]*\\])?)\\s*(?::=|([-+*/])?=(?!=))\\s*(.+?);?\\s*(?:(?://|#).*)?$`).exec(line);
  if (!m || m[3].includes(";")) return null;
  return m[2] ? `${name}${m[1]} ${m[2]} (${m[3]})` : m[3];
}

export function returned(line: string): string | null {
  return /(?:^|[\s:){])return\s+(.+?)(?:;[\s}]*)?\s*(?:(?:\/\/|#).*)?$/.exec(line)?.[1] ?? null;
}

// Parameter names of the answer's functions.
export function parameters(code: string, name: string, language: string): string[] {
  const before = language === "python" ? "def\\s+" : language === "rust" ? "fn\\s+" : language === "go" ? "func\\s+(?:\\([^)]*\\)\\s*)?" : "[\\w>*&]\\s*[\\s*&]";
  const at = new RegExp(`${before}${name}\\s*(?=\\()`).exec(code);
  const lambda = at ? null : new RegExp(`\\b${name}\\s*=\\s*\\[[^\\]]*\\]\\s*(?=\\()`).exec(code);
  const m = at ?? lambda;
  if (!m) return [];
  const list = upTo(code.slice(m.index + m[0].length), "(", ")");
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
