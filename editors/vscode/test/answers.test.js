import { expect, test } from "bun:test";
import { helpers, inputs, installCommands, isProgram, older, problems, stdinInComment } from "../answers";
import comments from "../../../tests/fixtures/example_comments.json";

test("inputs in comments", () => {
  expect(inputs("// input: n = 1\r\nint f;\n  # Input:  s = \"a\"\n// input:\nx // input: n = 2")).toEqual([{ line: 0, input: "n = 1" }, { line: 2, input: 's = "a"' }]);
});

test("what compilers say", () => {
  expect(problems("Compilation failed:\nline 1:23: error: use of undeclared identifier 'm'\n    1 | int f\nline 2:1: note: here\nline 4:2: warning: unused"))
    .toEqual([{ line: 1, column: 23, warning: false, text: "use of undeclared identifier 'm'" }, { line: 4, column: 2, warning: true, text: "unused" }]);
  expect(problems("error[E0308]: mismatched types\n  --> line 1:43\n   |")).toEqual([{ line: 1, column: 43, warning: false, text: "mismatched types" }]);
  expect(problems("# command-line-arguments\nline 1:28: undefined: m")).toEqual([{ line: 1, column: 28, warning: false, text: "undefined: m" }]);
  expect(problems("line 2: SyntaxError: '(' was never closed\n    return (n")).toEqual([{ line: 2, column: 0, warning: false, text: "SyntaxError: '(' was never closed" }]);
});

test("programs, and what they read", () => {
  expect(isProgram("#include <cstdio>\nint main() {\n}", "cpp")).toBe(true);
  expect(isProgram("// input: n = 1\nint f(int n) { return n; }\nint main() {}", "cpp")).toBe(false);
  expect(isProgram("n = int(input())", "python")).toBe(true);
  expect(isProgram("def f(n):\n    return n", "python")).toBe(false);
  // As crix and the page read them.
  for (const c of comments) expect([c.name, isProgram(c.code, c.language), stdinInComment(c.code) ?? ""]).toEqual([c.name, c.is_program, c.stdin]);
  expect(stdinInComment("int x;")).toBeUndefined();
});

test("the files beside an answer", () => {
  const files = ["sum.cpp", "sum.in", "sum_brute.py", "brute.cpp", "gen.py", "other.cpp", "sum"];
  expect(helpers("sum.cpp", files)).toEqual({ reference: "sum_brute.py", generator: "gen.py" });
  expect(helpers("other.cpp", files)).toEqual({ reference: "brute.cpp", generator: "gen.py" });
  expect(helpers("brute.cpp", ["brute.cpp", "a.cpp"])).toEqual({ reference: undefined, generator: undefined });
});

test("what the doctor says to type", () => {
  expect(installCommands("C and C++: missing clang\n\nTo install what is missing:\n  $ sudo apt-get install -y clang\n  $ go install x@latest\n")).toEqual(["sudo apt-get install -y clang", "go install x@latest"]);
  expect(installCommands("C and C++: ready\n")).toEqual([]);
});

test("versions", () => {
  expect([["0.9.1", "0.10.0"], ["0.1.0", "0.1.1"], ["0.0.0", "0.1.0"], ["1", "1.0.1"]].map(([a, b]) => older(a, b))).toEqual([true, true, true, true]);
  expect([["0.1.0", "0.1.0"], ["0.2.0", "0.1.9"], ["1.0.0", "0.9.9"]].map(([a, b]) => older(a, b))).toEqual([false, false, false]);
});
