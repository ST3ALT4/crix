import { expect, test } from "bun:test";
import type { Result, Scene, Step, Value } from "../src/protocol";
import { stops, tell } from "../src/story";

const step = (line: number, fn: string, vars: Record<string, string>, extra: Partial<Step> = {}): Step => ({
  line, function: fn, narration: "", scenes: [], watches: [], stack: [fn],
  vars: Object.entries(vars).map(([name, value]): Value => ({ name, value, type: "int" })), ...extra,
});
const result = (language: string, code: string, fn: string, steps: Step[], answer?: string): Result =>
  ({ type: "result", function: fn, language, code, steps, answer });

test("an assignment is told with its calculation, at the line that did it", () => {
  const code = "def f(n):\n    total = 1\n    total = total + n\n    return total\n";
  const story = tell(result("python", code, "f", [
    step(2, "f", { n: "4" }), step(3, "f", { n: "4", total: "1" }), step(4, "f", { n: "4", total: "5" }),
  ], "5"));
  expect(story[1].text).toBe("total is 1.");
  expect(story[2]).toMatchObject({ text: "total goes from 1 to 5.", why: "1 + 4 = 5", line: 3, key: true });
});

test("the last line of a call and what it gives back", () => {
  const code = "def f(n):\n    if n == 0:\n        return 0\n    return f(n - 1) + n\n";
  const story = tell(result("python", code, "f", [
    step(2, "f", { n: "1" }), step(4, "f", { n: "1" }),
    step(2, "f", { n: "0" }, { stack: ["f", "f"] }), step(3, "f", { n: "0" }, { stack: ["f", "f"] }),
    step(4, "f", { n: "1" }, { returned: "0" }),
  ], "1"));
  expect(story[2].calls.length).toBe(2);
  expect(story[4].text).toContain("gives back 0");
  expect(story[4].calls.length).toBe(1);
});

test("key steps are a part of all steps", () => {
  const code = "int f(int n) {\n  int i = 0;\n  while (i < n) {\n    i++;\n  }\n  return i;\n}\n";
  const story = tell(result("cpp", code, "f", [
    step(2, "f", { n: "1", i: "32767" }), step(3, "f", { n: "1", i: "0" }), step(4, "f", { n: "1", i: "0" }),
    step(3, "f", { n: "1", i: "1" }), step(6, "f", { n: "1", i: "1" }),
  ], "1"));
  expect(story[0].known.has("i")).toBe(false); // not set yet: garbage
  expect(story[1].known.has("i")).toBe(true);
  const all = stops(story, true), key = stops(story, false);
  expect(key.every((i) => all.includes(i))).toBe(true);
  expect(key.length).toBeLessThan(all.length);
});
