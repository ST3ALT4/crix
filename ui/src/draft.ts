// The code and the example input the reader is writing, before they are run.
import { asked, fill, functions, joined, plain, splitInputs, type Fn, type Inputs, type Param } from "./args";
import type { Answer } from "./protocol";

export interface Draft {
  language: string;
  code: string;
  input: string; // as text; "" = the code's own "input:" comment
  args?: Inputs; // typed into the boxes: these count, not `input`
  stdin?: string; // what a program reads; absent = the code's own "stdin:" comment
  fn?: string; // chosen by the reader; else the likeliest
}

export const EXAMPLE = "nums = [2,7,11,15], target = 9";

const newlines = (code: string) => code.replace(/\r\n?/g, "\n");
// Without the spaces that do not matter: those outside quotes.
const squeezed = (text: string) => text.replace(/("(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*')|\s/g, "$1");

// The example in a comment line of the code, as crix reads it.
export function inputInComment(code: string): string {
  return /^[ \t]*(?:\/\/|#)[ \t]*[Ii]nput:(.*)$/m.exec(code)?.[1].trim() ?? "";
}

// Lines after a "stdin:" comment, as crix reads them.
export function stdinInComment(code: string): string {
  // The same mark on each line: "#include" after "//" lines is code.
  const m = /^[ \t]*(\/\/|#)[ \t]*[Ss]tdin:(.*)((?:\n[ \t]*\1.*)*)/m.exec(code);
  if (!m) return "";
  const rest = m[3].split("\n").slice(1).map((l) => l.replace(/^[ \t]*(?:\/\/|#) ?/, ""));
  return [m[2].trim(), ...rest].filter((l, i) => i || l).map((l) => l + "\n").join("");
}

// Whether the code is a program of its own, which reads stdin, not a function to call: as crix decides it.
export function isProgram(code: string, language: string): boolean {
  if (inputInComment(code)) return false;
  if (language === "python") {
    const bare = code.replace(/("""|''')[\s\S]*?\1/g, "").replace(/#.*/g, "");
    return bare.split("\n").some((l) => /^(?:for|while|if|with|try|print)\b/.test(l)
      || (/^\w/.test(l) && !/^(?:import|from|def|class|async)\b/.test(l) && (/^\w+ *[(.]/.test(l) || /\b(?:input|stdin)\b/.test(l))));
  }
  const bare = code.replace(/\/\*[\s\S]*?\*\/|\/\/.*/g, "");
  return (language === "go" ? /\bfunc\s+main\s*\(/ : language === "rust" ? /\bfn\s+main\s*\(/ : /\bmain\s*\([^)]*\)\s*\{/).test(bare);
}
// The example a run was given, as text.
export const exampleOf = (a: { input?: string; stdin?: string } | null | undefined) => a?.stdin ?? a?.input ?? "";
export const stdinOf = (draft: Draft) => draft.stdin ?? stdinInComment(draft.code);

// What the input text holds for a run: nothing when the comment says the same,
// so that changing the comment works.
export function fieldInput(code: string, input: string): string {
  return squeezed(input) === squeezed(inputInComment(code)) ? "" : input;
}

// What the test case boxes show: the function, the others there are, and its arguments.
export interface Form { fn: Fn; names: string[]; params: Param[]; values: string[] }

export function formOf(draft: Draft): Form | null {
  if (isProgram(draft.code, draft.language)) return null;
  const given = draft.args ?? splitInputs(cleanInput(draft.input) || inputInComment(draft.code));
  const list = functions(draft.code, draft.language, given);
  const fn = list.find((f) => plain(f.name) === plain(draft.fn ?? "")) ?? list[0];
  if (!fn) return null;
  const params = asked(fn, draft.language, given);
  return { fn, names: list.map((f) => f.name), params, values: fill(params, given) };
}

export const argsOf = (form: Form, values: string[]): Inputs => form.params.map((p, i) => ({ name: p.name, value: values[i] ?? "" }));

// After a change to another function or other code: only values whose argument
// is still there stay. A renamed argument, in the same code, keeps its value.
export function onlyNamed(draft: Draft): Draft {
  const form = draft.args && formOf(draft);
  return form ? { ...draft, args: draft.args!.filter((a) => form.params.some((p) => plain(p.name) === plain(a.name))) } : draft;
}

export function draftOf(a: Answer): Draft {
  const code = newlines(a.code);
  const draft: Draft = { language: a.language, code, input: fieldInput(code, a.input ?? "") };
  if (a.stdin !== undefined && a.stdin !== stdinInComment(code)) draft.stdin = a.stdin;
  return a.function && formOf(draft)?.fn.name !== a.function ? { ...draft, fn: a.function } : draft;
}

export const sameCode = (draft: Draft, a: Answer) => draft.code === newlines(a.code) && draft.language === a.language;

// Whether a run was of this test case.
export function sameCase(draft: Draft, a: Answer): boolean {
  const mine = runMessage(draft), theirs = runMessage(draftOf(a));
  if (!("message" in mine) || !("message" in theirs)) return false;
  if (mine.message.stdin !== undefined || theirs.message.stdin !== undefined) return mine.message.stdin === theirs.message.stdin;
  const key = (m: { input?: string; function?: string }) =>
    `${m.function ?? ""}:${splitInputs(m.input ?? inputInComment(draft.code)).map((i) => plain(i.name) + "=" + squeezed(i.value)).sort().join()}`;
  return key(mine.message) === key(theirs.message);
}

// An example copied from LeetCode comes with its output.
const cleanInput = (text: string) => text.replace(/^\s*(?:Output|Explanation)\s*:[\s\S]*/im, "").replace(/^\s*input\s*:/i, "").trim();
export const readableInput = (text: string) => /^\s*\w+\s*=/.test(cleanInput(text));

type Run = { type: "run"; language: string; code: string; input?: string; stdin?: string; function?: string };

// The message that runs the draft, or what is missing from it.
export function runMessage(draft: Draft): { message: Run } | { problem: string } {
  if (!draft.code.trim()) return { problem: "There is no code yet. Paste or type your answer first." };
  const message: Run = { type: "run", language: draft.language, code: draft.code };
  if (isProgram(draft.code, draft.language)) return { message: { ...message, stdin: stdinOf(draft) } };
  const form = formOf(draft);
  if (!form) {
    const input = cleanInput(draft.input);
    if (input ? !readableInput(input) : !inputInComment(draft.code))
      return { problem: `${input ? "Write the input" : "Add an example input,"} like this: ${EXAMPLE}` };
    return { message: { ...message, ...(input && { input }) } };
  }
  // In C an empty one may be a size under another name, which crix fills in.
  const missing = draft.language === "c" && form.values.some(Boolean) ? []
    : form.params.filter((p, i) => !p.optional && !form.values[i].trim()).map((p) => p.name);
  if (missing.length) return { problem: `Give ${missing.join(", ").replace(/, ([^,]*)$/, " and $1")} a value in the test case.` };
  return { message: { ...message, input: joined(form.params, form.values), function: form.fn.name } };
}
