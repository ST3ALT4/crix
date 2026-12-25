import { expect, test } from "bun:test";
import { draftOf, fieldInput, inputInComment, runMessage, sameCode, type Draft } from "../src/draft";

const py = "# input: n = 3\ndef f(n):\n    return n";
const draft = (d: Partial<Draft>): Draft => ({ language: "python", code: "def f(n):\n    return n", input: "n = 3", ...d });

test("the example in a comment", () => {
  expect(inputInComment(py)).toBe("n = 3");
  expect(inputInComment("int x;\n  //Input: a = [1], b = 2 \n")).toBe("a = [1], b = 2");
  expect(inputInComment("// the input: n = 3")).toBe("");
  // The field stays empty when it would repeat the comment, or changing the comment would do nothing.
  expect(fieldInput(py, "n=3")).toBe("");
  expect(fieldInput(py, "n = 4")).toBe("n = 4");
  // Spaces inside quotes are part of the value.
  expect(fieldInput('# input: s = "ab"', 's = "a b"')).toBe('s = "a b"');
  expect(fieldInput('# input: s = "a b", n = 1', 's="a b",n=1')).toBe("");
});

test("a draft from the code crix has", () => {
  const file = draftOf({ language: "python", code: py.replaceAll("\n", "\r\n"), input: "n = 3" });
  expect(file).toEqual({ language: "python", code: py, input: "" });
  expect(sameCode(file, { language: "python", code: py })).toBe(true);
  expect(sameCode(file, { language: "c", code: py })).toBe(false);
});

test("the run message", () => {
  expect(runMessage(draft({}))).toEqual({ message: { type: "run", ...draft({}) } });
  expect(runMessage(draft({ code: py, input: " " }))).toEqual({ message: { type: "run", language: "python", code: py } });
  expect(runMessage(draft({ input: "Input: a = [1],\nb = 2\nOutput: 3" }))).toHaveProperty("message.input", "a = [1],\nb = 2");
  expect(runMessage(draft({ code: " \n" }))).toHaveProperty("problem");
  expect(runMessage(draft({ input: "" }))).toHaveProperty("problem");
  expect(runMessage(draft({ input: "3" }))).toHaveProperty("problem");
});

test("the function crix was started with", () => {
  const given = { language: "python", code: py, function: "f" };
  expect(runMessage(draft({}), given)).toHaveProperty("message.function", "f");
  expect(runMessage(draft({ code: "def ff(n): return n" }), given)).not.toHaveProperty("message.function");
  expect(runMessage(draft({ language: "c" }), given)).not.toHaveProperty("message.function");
});
