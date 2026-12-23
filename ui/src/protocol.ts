// Messages from crix, as docs/PROTOCOL.md describes them.

export interface Cell {
  label: string;
  value: string;
  prev?: string;
  changed?: boolean;
  fields?: { name: string; value: string }[];
}

export interface Pointer {
  label: string;
  at: number;
}

export interface Scene {
  title: string;
  type: string;
  layout: string;
  compareText?: string;
  scope?: string;
  window?: [number, number];
  focus?: number;
  compare?: [number, number];
  cells: Cell[];
  pointers: Pointer[];
  nodes?: { id: string; label: string; changed?: boolean; pointers?: string[] }[];
  edges?: { from: string; to: string; label: string; changed?: boolean }[];
}

export interface Value {
  name: string;
  value: string;
  type?: string;
  changed?: boolean;
}

export interface Step {
  line: number; // in the answer, from 1; 0 = outside it
  function: string;
  narration: string;
  stdout?: string;
  scenes: Scene[];
  watches: Value[];
  vars: Value[];
  stack: string[];
}

export interface Result {
  type: "result";
  function: string;
  language: string;
  code: string;
  warning?: string;
  steps: Step[];
}

export type Message =
  | { type: "hello"; editor: boolean }
  | { type: "stage"; stage: string }
  | { type: "error"; stage: string; message: string }
  | { type: "step"; step: number }
  | { type: "move"; by: number }
  | Result;

export const STAGES: Record<string, string> = {
  harness: "Setting up the example input…",
  lsp: "Reading the code…",
  compile: "Compiling…",
  trace: "Running it step by step…",
  plan: "Planning the animation…",
};
