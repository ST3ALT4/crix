// Runs of wrong answers, as the engine traced them.
import { describe, expect, test } from "bun:test";
import runs from "../../tests/fixtures/wrong_outputs.json";
import { origin, parts } from "../src/origin";
import type { Result, Step } from "../src/protocol";

const real = (name: keyof typeof runs) => runs[name] as unknown as Result;
const told = (r: Result) => origin(r).map((c) => [c.line, c.text, c.why, c.note].filter(Boolean).join(" | "));

describe("a wrong output is followed back", () => {
  test("to the constant that a loop never beat", () => expect(told(real("kadane"))).toEqual([
    "15 | Prints 0.", "13 | best stays 0. | max(0, 0) = 0", "12 | sum becomes 0. | max(0, 0 + -2) = 0", "8 | best is set to 0.",
  ]));
  test("to the line that did not run", () => expect(told(real("best"))).toEqual([
    "9 | largest gives back 0.", "3 | best is set to 0. | Line 6 did not run: -190784983 > 0 is not true.",
  ]));
  test("through the cells of a table", () => expect(told(real("stairs"))).toEqual([
    "8 | climb gives back 5.", "7 | dp[5] becomes 5. | 3 + 2 = 5", "7 | dp[4] becomes 3. | 2 + 1 = 3", "7 | dp[3] becomes 2. | 1 + 1 = 2", "5 | dp[2] is set to 1.", "4 | dp[1] is set to 1.",
  ]));
  test("to an element of the input that nothing changed", () => expect(told(real("moves"))).toEqual([
    "nums[3] is 3 in the end, not 0.", "nums[3] is 3, from the input: no line changed it.",
  ]));
  test("to the condition that chose what is printed", () => expect(told(real("yes"))).toEqual([
    "9 | Prints NO. | because 5 > 5 is not true", "5 | a is 5, read from the input.", "5 | b is 5, read from the input.",
  ]));
  test("with the rounds of a loop in one", () => expect(told(real("sum"))).toEqual(["8 | total gives back 9.", "6 | sum goes 0 → 2 → 5 → 9.", "4 | sum is set to 0."]));
  test("to the return that was not reached", () => expect(told(real("search"))).toEqual(["10 | search gives back -1. | Line 6 did not run: 0 < 0 is not true."]));
  test("through calls", () => expect(told(real("depth")).slice(0, 3)).toEqual(["8 | maxDepth gives back 2. | min(1, 2) + 1 = 2", "7 | right becomes 2.", "8 | maxDepth gives back 2. | min(1, 1) + 1 = 2"]));
});

test("every step it points at is one its line has led to", () => {
  for (const r of Object.values(runs) as unknown as Result[])
    for (const c of origin(r)) if (c.line) expect(r.steps.slice(0, c.step + 1).some((s) => s.line === c.line)).toBe(true);
});

const step = (line: number, vars: Record<string, string>, more: Partial<Step> = {}): Step =>
  ({ line, scenes: [], watches: [], stack: ["f"], vars: Object.entries(vars).map(([name, value]) => ({ name, value })), ...more });
const run = (code: string, steps: Step[], got: string, language = "python"): Result =>
  ({ type: "result", function: "f", language, code, steps, input: "", check: { found: true, tried: 1, compared: true, how: "wrong", example: false, step: steps.length - 2, expected: "0", got } }) as Result;

describe("it says nothing", () => {
  test("of a line that ran later", () => {
    const code = "def f(xs):\n    b = 0\n    for x in xs:\n        if x > 1:\n            b = x\n    return b\n";
    const steps = [step(2, {}), step(3, { b: "0" }), step(4, { b: "0", x: "1" }), step(3, { b: "0", x: "1" }), step(4, { b: "0", x: "2" }), step(5, { b: "0", x: "2" }), step(3, { b: "2", x: "2" }), step(6, { b: "2", x: "2" }), step(0, {}, { stack: [] })];
    const all = told(run(code, steps, "2"));
    expect(all.slice(0, 2)).toEqual(["6 | f gives back 2.", "5 | b becomes 2."]);
    expect(all.join()).not.toContain("did not run");
  });
  test("of a crash, or an output it can tell nothing about", () => {
    const r = run("def f():\n    return g()\n", [step(2, {}), step(0, {}, { stack: [] })], "3");
    expect(origin(r)).toEqual([]);
    expect(origin({ ...r, check: { ...r.check!, how: "crash" } })).toEqual([]);
  });
});

test("one of two variables set together", () => {
  const code = "def f(a, b):\n    a, b = b, a + b\n    return a\n";
  expect(told(run(code, [step(2, { a: "1", b: "2" }), step(3, { a: "2", b: "3" }), step(0, {}, { stack: [] })], "2"))).toEqual(["3 | f gives back 2.", "2 | a becomes 2."]);
});

test("parts between commas", () => expect(parts('a, f(b, c), "x,y", d[1, 2]')).toEqual(["a", "f(b, c)", '"x,y"', "d[1, 2]"]));
