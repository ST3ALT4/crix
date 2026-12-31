import { expect, test } from "bun:test";
import { draftOf, fieldInput, formOf, inputInComment, isProgram, onlyNamed, runMessage, sameCase, sameCode, stdinInComment, type Draft } from "../src/draft";
import comments from "../../tests/fixtures/example_comments.json";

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
  expect(runMessage(draft({}))).toEqual({ message: { type: "run", ...draft({}), function: "f" } });
  expect(runMessage(draft({ code: py, input: " " }))).toEqual({ message: { type: "run", language: "python", code: py, input: "n = 3", function: "f" } });
  expect(runMessage(draft({ code: "def f(a, b): pass", input: "Input: a = [1],\nb = 2\nOutput: 3" }))).toHaveProperty("message.input", "a = [1], b = 2");
  expect(runMessage(draft({ code: " \n" }))).toHaveProperty("problem");
  expect(runMessage(draft({ input: "" }))).toHaveProperty("problem");
  expect(runMessage(draft({ input: "3" }))).toHaveProperty("problem");
});

test("the function: the likeliest, or the one that was chosen while the code has it", () => {
  const code = "def g(n): pass\ndef f(n): pass";
  expect(runMessage(draft({ code }))).toHaveProperty("message.function", "f");
  expect(runMessage(draft({ code, fn: "g" }))).toHaveProperty("message.function", "g");
  expect(runMessage(draft({ fn: "g" }))).toHaveProperty("message.function", "f");
  expect(draftOf({ language: "python", code, function: "g" }).fn).toBe("g");
  expect(draftOf({ language: "python", code, function: "f" }).fn).toBeUndefined();
});

test("values stay with their argument when the function or the code changes", () => {
  const args = [{ name: "s", value: "ab" }, { name: "n", value: "4" }];
  const code = "def f(s, n): pass\ndef g(n, k): pass";
  expect(formOf(onlyNamed(draft({ code, args, fn: "g" })))?.values).toEqual(["4", ""]);
  expect(formOf(onlyNamed(draft({ code, args, fn: "f" })))?.values).toEqual(["ab", "4"]);
  expect(formOf(draft({ code: "def f(text, n): pass", args }))?.values).toEqual(["ab", "4"]); // renamed
});

test("whether a run was of this test case", () => {
  const run = { language: "python", code: draft({}).code, input: "n=3", function: "f" };
  expect(sameCase(draft({}), run)).toBe(true);
  expect(sameCase(draft({ args: [{ name: "n", value: "4" }] }), run)).toBe(false);
  expect(sameCase(draft({ args: [{ name: "n", value: "" }] }), run)).toBe(false);
});

const cpp = "#include <iostream>\nint main() {\n  int n; std::cin >> n;\n}\n";

test("a program and what it reads", () => {
  expect(isProgram(cpp, "cpp")).toBe(true);
  expect(isProgram("// int main() {}\nint f(int n) { return n; }", "cpp")).toBe(false);
  expect(isProgram("import sys\nn = int(input())\nprint(n)", "python")).toBe(true);
  expect(isProgram("class Solution:\n    def f(self, n):\n        print(n)", "python")).toBe(false);
  expect(isProgram(py + "\nprint(f(3))", "python")).toBe(false); // it says what to call it with
  expect(isProgram("package main\nfunc main() {\n}", "go")).toBe(true);
  expect(isProgram("fn main() {\n}", "rust")).toBe(true);
  // As crix and VS Code read them.
  for (const c of comments) expect([c.name, isProgram(c.code, c.language), stdinInComment(c.code.replace(/\r/g, ""))]).toEqual([c.name, c.is_program, c.stdin]);

  const program: Draft = { language: "cpp", code: cpp, input: "" };
  expect(formOf(program)).toBeNull();
  expect(runMessage(program)).toEqual({ message: { type: "run", language: "cpp", code: cpp, stdin: "" } });
  expect(runMessage({ ...program, stdin: "4\n" })).toHaveProperty("message.stdin", "4\n");
  expect(draftOf({ language: "cpp", code: cpp, stdin: "4\n" })).toEqual({ ...program, stdin: "4\n" });
  expect(sameCase({ ...program, stdin: "4\n" }, { language: "cpp", code: cpp, stdin: "4\n" })).toBe(true);
  expect(sameCase({ ...program, stdin: "5\n" }, { language: "cpp", code: cpp, stdin: "4\n" })).toBe(false);
});
