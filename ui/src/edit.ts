// Changing a value: which ones can be, and what the reader typed as the
// language writes it.
import type { Edit, Result, Scene, Step } from "./protocol";

const NUMBER = /^-?\d+(\.\d+)?$/;
const QUOTED = /^'(\\.|[^'\\])*'$|^"(\\.|[^"\\])*"$/;
const TRUTH = /^(true|false)$/i;

const isPlain = (value: string) => NUMBER.test(value) || QUOTED.test(value) || TRUTH.test(value);

// Values of variables. Only Python lets the debugger replace a whole string.
export const canEdit = (value: string, language: string) =>
  isPlain(value) && !(language !== "python" && /^"/.test(value)) && !(language !== "python" && QUOTED.test(value) && value.length > 4);

// The name of a drawn element for the debugger, null if it cannot be changed.
export function elementName(scene: Scene, step: Step, language: string, index: number | string, value: string): string | null {
  const variable = step.vars.find((v) => v.name === scene.title);
  if (!variable || variable.outer || step.line < 1) return null;
  if (/^[({]./s.test(value)) return null; // a pair or a struct
  if (scene.layout === "GRID") return canEdit(value, language) ? `${scene.title}[${String(index).replace(",", "][")}]` : null;
  if (scene.layout !== "ARRAY" && !(scene.layout === "STACK" && /^list$|vector|Vec</.test(scene.type) && !/stack/.test(scene.type))) return null;
  const text = /string|str\b|String|char/.test(scene.type) && !/vector|Vec|list/.test(scene.type);
  if (text) return language === "cpp" || language === "c" ? `${scene.title}[${index}]` : null; // Python's and Rust's cannot change
  return canEdit(value, language) ? `${scene.title}[${index}]` : null;
}

// What was typed as a literal of the same kind as the old value.
export function literal(typed: string, old: string, language: string, type = ""): { value: string } | { error: string } {
  const t = typed.trim();
  if (t.length > 200) return { error: "That is too long." };
  if (NUMBER.test(old)) {
    if (!NUMBER.test(t)) return { error: "Type a number." };
    return old.includes(".") || /double|float|f64|f32/.test(type) || language === "python" || !t.includes(".") ? { value: t } : { error: "Type a whole number." };
  }
  if (TRUTH.test(old)) {
    if (!TRUTH.test(t)) return { error: "Type true or false." };
    const v = t.toLowerCase();
    return { value: language === "python" ? v[0].toUpperCase() + v.slice(1) : v };
  }
  const inner = QUOTED.test(t) ? t.slice(1, -1) : t.replace(/\\[nrt0\\'"]|[\\'"]/g, (c) => (c.length > 1 ? c : `\\${c}`));
  const one = language !== "python"; // a single character
  if (one && !/^(\\.|[^\\])$/u.test(inner)) return { error: "Type one character." };
  return { value: old[0] === '"' ? `"${inner}"` : `'${inner}'` };
}

// The edits after one more at `step` (of the whole trace). Those after it are
// dropped: from there on the run takes another course.
export const withEdit = (edits: Edit[], step: number, name: string, value: string) =>
  [...edits.filter((e) => e.applied && (e.step < step || (e.step === step && e.name !== name))), { step, name, value }].map(({ step, name, value }) => ({ step, name, value }));
export const withoutEdit = (edits: Edit[], gone: Edit) =>
  edits.filter((e) => e.applied && e !== gone && e.step <= gone.step).map(({ step, name, value }) => ({ step, name, value }));

export const editsAt = (result: Result, i: number) => (result.edits ?? []).filter((e) => e.applied && e.step === (result.first ?? 0) + i);

// The step as its line left it, before the reader's change.
export function unedited(step: Step, edits: Edit[]): Step {
  let { vars, scenes } = step;
  for (const e of edits) {
    if (!e.before) continue;
    const m = /^(\w+)((?:\[\d+\])*)$/.exec(e.name);
    if (!m) continue;
    if (!m[2]) vars = vars.map((v) => (v.name === e.name && !v.outer ? { ...v, value: e.before! } : v));
    else {
      const index = m[2].slice(1, -1).replace("][", ",");
      scenes = scenes.map((s) => (s.title !== m[1] ? s : {
        ...s,
        cells: s.layout === "GRID" ? s.cells : s.cells.map((c, k) => (String(k) === index ? { ...c, value: e.before! } : c)),
        nodes: s.layout === "GRID" ? s.nodes?.map((n) => (n.id === index ? { ...n, label: e.before! } : n)) : s.nodes,
      }));
    }
  }
  return { ...step, vars, scenes };
}
