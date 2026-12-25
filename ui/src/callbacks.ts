// Functions of the answer that library code calls: the comparator of a sort, the
// key of a max, the body of a for_each. And what a sort did.
import { parameterNames, parameters, uncommented, upTo } from "./expr";
import type { Scene } from "./protocol";

interface Lambda {
  from: number; // its lines
  to: number;
  name?: string; // of the variable it is put in
  params: string[];
  runs: boolean; // called where it is written: "[&] { … }()"
}

export interface Callback {
  params: string[];
  orders: boolean; // it tells a sort, a heap or a search which value comes first
  sorts: boolean;
  inline?: boolean; // not a function: Python's "f(x) for x in xs"
}

const QUOTED = /'(?:\\.|[^'\\\n])*'|"(?:\\.|[^"\\\n])*"/g;
const escaped = (s: string) => s.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
const ORDERING = /sort|nth_element|(?:min|max)_?element|_bound|heap|\bkey\s*=|\.(?:push|pop|insert|emplace)\w*\s*\(/i;
const COMPARISON = /^operator\s*[<>=!]=?$|^__(?:lt|gt|le|ge|eq|ne|hash)__$/;

export interface Statement { text: string; end: number }

export function codeReader(code: string, language: string) {
  const lines = code.split("\n").map((l) => uncommented(l, language));
  const all = lines.join("\n");
  const lineAt = (offset: number) => all.slice(0, offset).split("\n").length;
  const statements = new Map<number, Statement>();

  // The statement that starts on a line: to where its "(" are closed.
  function statement(line: number): Statement {
    const known = statements.get(line);
    if (known) return known;
    let end = line, depth = 0;
    for (; end <= lines.length; ++end) {
      for (const c of (lines[end - 1] ?? "").replace(QUOTED, "").match(/[()]/g) ?? []) depth += c === "(" ? 1 : -1;
      if (depth <= 0) break;
    }
    if (depth > 0) end = line;
    const out = { text: lines.slice(line - 1, end).join("\n").trim(), end };
    statements.set(line, out);
    return out;
  }

  const lambdas: Lambda[] = [];
  const nameBefore = (offset: number) => /(\w+)\s*:?=\s*$/.exec(all.slice(0, offset))?.[1];
  if (language === "python")
    for (const m of all.matchAll(/\blambda\b([^:\n]*):/g)) {
      const line = lineAt(m.index);
      lambdas.push({ from: line, to: line, name: nameBefore(m.index), params: parameterNames(m[1], language), runs: false });
    }
  else if (language === "cpp" || language === "go")
    for (const m of all.matchAll(language === "go" ? /\bfunc\s*(?=\()/g : /(?<![\w\])]\s*)\[[^[\]]*\]\s*(?=[({])/g)) {
      const start = m.index + m[0].length;
      const list = all[start] === "(" ? upTo(all.slice(start), "(", ")") : "";
      const open = /^[^{;\n]*\{/.exec(all.slice(all[start] === "(" ? start + list.length + 2 : start));
      if (!open) continue; // a type, or an array's size
      const body = (all[start] === "(" ? start + list.length + 2 : start) + open[0].length - 1;
      const close = body + upTo(all.slice(body), "{", "}").length + 1;
      lambdas.push({ from: lineAt(m.index), to: lineAt(close), name: nameBefore(m.index), params: parameterNames(list, language), runs: /^\s*\(/.test(all.slice(close + 1)) });
    }
  // The innermost one a line is in.
  const lambdaAt = (line: number) => lambdas.filter((l) => l.from <= line && line <= l.to).sort((a, b) => a.to - a.from - (b.to - b.from))[0];

  const isLambda = (name: string) => name === "operator()" || name === "<lambda>" || /\.func\d+(?:\.\d+)*$/.test(name);

  // Whether library code called `name`, now on `line`, for the statement on
  // `callerLine`. null: the answer calls it itself, or it is not certain.
  function callback(name: string, line: number, callerLine: number): Callback | null {
    const { text, end } = statement(callerLine);
    if (!text) return null;
    if (/^<(?!lambda)\w+>$/.test(name)) return { params: [], orders: false, sorts: false, inline: true };
    const calls = (n: string) => new RegExp(`(?<!\\w)${escaped(n)}\\s*\\(`).test(text);
    const sorts = /sort/i.test(text), orders = sorts || ORDERING.test(text);
    if (isLambda(name)) {
      const l = lambdaAt(line);
      if (l) {
        const recursion = callerLine > l.from && callerLine <= l.to;
        const fromTable = (line > end || l.to < callerLine) && /\]\s*\(/.test(text); // ops["+"](a, b)
        if (l.runs || recursion || fromTable || (l.name && calls(l.name))) return null;
      }
      return { params: l?.params ?? (name === "operator()" ? parameters(code.replace(/operator\s*\(\s*\)/g, "comparing"), "comparing", language) : []), orders, sorts };
    }
    if (COMPARISON.test(name)) return { params: parameters(code, name, language), orders: true, sorts };
    if (calls(name) || !new RegExp(`[(,=]\\s*&?(?:self\\.|\\w+::)?${escaped(name)}\\s*[,)]`).test(all)) return null;
    return { params: parameters(code, name, language), orders, sorts };
  }

  // Whether a statement sorts all of a variable: "only", if it does nothing before that.
  function sortsAll(line: number, title: string): "only" | "maybe" | null {
    const { text } = statement(line);
    if (!/sort/i.test(text)) return null;
    const t = escaped(title);
    const m = new RegExp([
      `(?:std::)?(?:stable_)?sort\\(\\s*${t}\\.r?begin\\(\\)\\s*,\\s*${t}\\.r?end\\(\\)\\s*[,)]`,
      `(?:std::)?ranges::(?:stable_)?sort\\(\\s*${t}\\s*[,)]`,
      `qsort\\(\\s*${t}\\s*,`,
      `${t}\\.sort(?:_unstable)?(?:_by(?:_cached)?(?:_key)?)?\\(`,
      `${t}\\s*=\\s*sorted\\(\\s*${t}\\s*[,)]`,
      `(?:sort|slices)\\.(?:Ints|Strings|Float64s|Slice|SliceStable|Sort\\w*)\\(\\s*${t}\\s*[,)]`,
    ].map((p) => `(?<![\\w.:])${p}`).join("|")).exec(text);
    return m && (m.index === 0 ? "only" : "maybe");
  }

  return { statement, lambdaAt, isLambda, callback, sortsAll };
}

// The values of a list, or the rows of a table, as they are drawn.
export function itemsOf(s: Scene): string[] {
  if (s.layout !== "GRID") return s.cells.map((c) => c.value);
  const cols = s.cols ?? 0;
  return Array.from({ length: s.rows ?? 0 }, (_, r) => `[${(s.nodes ?? []).slice(r * cols, (r + 1) * cols).map((n) => n.label).filter(Boolean).join(", ")}]`);
}

// "[1, 3], [1, 5], …": as many whole items as fit.
export function listed(items: string[], max = 60): string {
  let text = "";
  for (const [i, item] of items.entries()) {
    const next = i ? `${text}, ${item}` : item;
    if (next.length > max) return text ? `${text}, …` : "";
    text = next;
  }
  return text;
}
