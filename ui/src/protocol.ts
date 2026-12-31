// Messages from crix, as docs/PROTOCOL.md describes them.
import type { Walk } from "./graph";

export interface Cell {
  label: string;
  value: string;
  prev?: string;
  changed?: boolean;
  fields?: { name: string; value: string }[];
}

interface Pointer {
  label: string;
  at: number;
}

export interface Scene {
  title: string;
  type: string;
  layout: string;
  window?: [number, number];
  focus?: number;
  compare?: [number, number];
  cells?: Cell[]; // not of tables and linked structures
  total?: number; // when only the first values were read
  pointers: Pointer[];
  null?: boolean; // linked structures: the variable points nowhere
  rows?: string[][]; // of a table, all of one length: "" = no such cell
  focusRow?: number;
  focusCol?: number;
  focusNames?: [string, string];
  rowMarkers?: Pointer[]; // tables: every variable the code finds a row with
  nodes?: { id: string; label: string; changed?: boolean; loose?: boolean; pointers?: string[] }[];
  walk?: Walk; // set by the page, on graphs
  edges?: { from: string; to: string; label: string; changed?: boolean }[];
}

export interface Value {
  name: string;
  value: string;
  type?: string;
  changed?: boolean;
  outer?: boolean; // of the caller, not of the function running now
  member?: boolean; // set by the page: a field of this / self
}

export interface Step {
  line: number; // in the answer, from 1; 0 = outside it
  stdout?: string;
  returned?: string; // by the call that ended just before this step
  scenes: Scene[];
  watches: Value[];
  vars: Value[];
  stack: string[];
}

// A value the reader put into the run, before a step's line.
export interface Edit {
  step: number; // of the whole trace: Result.first + the step's place in `steps`
  name: string;
  value: string;
  applied?: boolean;
  before?: string;
  after?: string;
}

// What a search for a failing input found; the result it comes with is of that input.
export interface Check {
  found: boolean;
  tried: number; // inputs
  compared: boolean; // with a reference or an expected output
  note?: string;
  how?: "wrong" | "crash" | "endless";
  example?: boolean; // the example itself fails
  step?: number; // where to look first: a place in `steps`
  expected?: string;
  got?: string;
  reason?: string;
  line?: number;
  passes?: string; // a similar input that works
  doubt?: string; // why the problem may rule the input out
}

export interface Result {
  type: "result";
  function: string;
  language: string;
  code: string;
  answer?: string;
  input?: string;
  stdin?: string; // of a program, instead of `input`
  check?: Check;
  first?: number;
  edits?: Edit[];
  ended?: { how: "crashed" | "stalled" | "step limit"; line: number; reason?: string }; // absent when it finished
  run?: number; // the code it ran; see docs/PROTOCOL.md
  steps: Step[];
}

// Code to run, with its example input.
export interface Answer {
  language: string;
  code: string;
  input?: string;
  stdin?: string;
  function?: string;
}

export type Message =
  | { type: "hello"; editor: boolean; answer?: Answer } // answer: the last one CRIX ran
  | { type: "stage"; stage: string; run?: number }
  | { type: "error"; stage: string; message: string; run?: number }
  | { type: "step"; step: number }
  | { type: "move"; by: number }
  | Result;

export const STAGES: Record<string, string> = {
  check: "Trying many inputs…",
  harness: "Setting up the example input…",
  lsp: "Reading the code…",
  compile: "Compiling…",
  trace: "Running it step by step…",
  plan: "Planning the animation…",
};
