// The code and the example input the reader is writing, before they are run.
import type { Answer } from "./protocol";

export interface Draft {
  language: string;
  code: string;
  input: string; // "" = the code's own "input:" comment
}

export const EXAMPLE = "nums = [2,7,11,15], target = 9";

const newlines = (code: string) => code.replace(/\r\n?/g, "\n");
// Without the spaces that do not matter: those outside quotes.
const squeezed = (text: string) => text.replace(/("(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*')|\s/g, "$1");

// The example in a comment line of the code, as crix reads it.
export function inputInComment(code: string): string {
  return /^[ \t]*(?:\/\/|#)[ \t]*[Ii]nput:(.*)$/m.exec(code)?.[1].trim() ?? "";
}

// What the input field holds for a run: nothing when the comment says the same,
// so that changing the comment works.
export function fieldInput(code: string, input: string): string {
  return squeezed(input) === squeezed(inputInComment(code)) ? "" : input;
}

export function draftOf(a: Answer): Draft {
  const code = newlines(a.code);
  return { language: a.language, code, input: fieldInput(code, a.input ?? "") };
}

export const sameCode = (draft: Draft, a: Answer) => draft.code === newlines(a.code) && draft.language === a.language;

// An example copied from LeetCode comes with its output.
const cleanInput = (text: string) => text.replace(/^\s*(?:Output|Explanation)\s*:[\s\S]*/im, "").replace(/^\s*input\s*:/i, "").trim();
export const readableInput = (text: string) => /^\s*\w+\s*=/.test(cleanInput(text));

// The message that runs the draft, or what is missing from it. `given` is the
// answer crix was started with: its function is kept while the code has it.
export function runMessage(draft: Draft, given?: Answer): { message: object } | { problem: string } {
  if (!draft.code.trim()) return { problem: "There is no code yet. Paste or type your answer first." };
  const input = cleanInput(draft.input);
  if (input ? !readableInput(input) : !inputInComment(draft.code))
    return { problem: input ? `Write the input like this: ${EXAMPLE}` : `Add an example input, like this: ${EXAMPLE}` };
  const name = given?.language === draft.language ? given.function : undefined;
  const kept = name && draft.code.split(/[^\w]+/).includes(name);
  return { message: { type: "run", language: draft.language, code: draft.code, ...(input && { input }), ...(kept && { function: name }) } };
}
