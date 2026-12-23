import { expect, test } from "bun:test";
import { canEdit, elementName, literal, withEdit, withoutEdit } from "../src/edit";
import type { Edit, Result, Scene, Step } from "../src/protocol";
import { tell } from "../src/story";

const step = (line: number, vars: Record<string, string>, scenes: Scene[] = []): Step => ({
  line, function: "f", narration: "", scenes, watches: [], stack: ["f"], vars: Object.entries(vars).map(([name, value]) => ({ name, value })),
});

test("typed text becomes a literal of the old kind", () => {
  expect(literal(" 7 ", "3", "cpp")).toEqual({ value: "7" });
  expect(literal("x", "3", "cpp")).toHaveProperty("error");
  expect(literal("2.5", "3", "c")).toHaveProperty("error");
  expect(literal("true", "False", "python")).toEqual({ value: "True" });
  expect(literal("b", "'a'", "cpp")).toEqual({ value: "'b'" });
  expect(literal("bc", "'a'", "cpp")).toHaveProperty("error");
  expect(literal("it's", "'abc'", "python")).toEqual({ value: "'it\\'s'" });
});

test("what can be changed", () => {
  expect(canEdit("12", "rust")).toBe(true);
  expect(canEdit("[1, 2]", "python")).toBe(false);
  expect(canEdit("\"abc\"", "cpp")).toBe(false);
  const scene = (layout: string, type: string): Scene => ({ title: "s", type, layout, cells: [], pointers: [] });
  const at = step(3, { s: "?" });
  expect(elementName(scene("ARRAY", "std::vector<int>"), at, "cpp", 2, "5")).toBe("s[2]");
  expect(elementName(scene("GRID", "list"), at, "python", "1,2", "'1'")).toBe("s[1][2]");
  expect(elementName(scene("ARRAY", "str"), at, "python", 0, "a")).toBe(null);
  expect(elementName(scene("ARRAY", "std::string"), at, "cpp", 0, "a")).toBe("s[0]");
  expect(elementName(scene("QUEUE", "std::queue<int>"), at, "cpp", 0, "5")).toBe(null);
});

test("a change drops those after it; undoing one too", () => {
  const edits: Edit[] = [{ step: 2, name: "a", value: "1", applied: true }, { step: 5, name: "b", value: "2", applied: true }, { step: 3, name: "c", value: "9", applied: false }];
  expect(withEdit(edits, 4, "a", "8")).toEqual([{ step: 2, name: "a", value: "1" }, { step: 4, name: "a", value: "8" }]);
  expect(withEdit(edits, 2, "a", "8")).toEqual([{ step: 2, name: "a", value: "8" }]);
  expect(withoutEdit(edits, edits[0])).toEqual([]);
  expect(withoutEdit(edits, edits[1])).toEqual([{ step: 2, name: "a", value: "1" }]);
});

test("the story tells the line's own work and the reader's change apart", () => {
  const result: Result = {
    type: "result", function: "f", language: "python", code: "def f(n):\n    a = 1\n    b = a + n\n    return b\n", first: 6,
    edits: [{ step: 7, name: "a", value: "10", applied: true, before: "1", after: "10" }],
    steps: [step(2, { n: "4" }), step(3, { n: "4", a: "10" }), step(4, { n: "4", a: "10", b: "14" })],
  };
  const story = tell(result);
  expect(story[1]).toMatchObject({ text: "a is 1. You set a to 10 (it was 1).", key: true });
  expect(story[2]).toMatchObject({ text: "b is 14.", why: "10 + 4 = 14" });
});
