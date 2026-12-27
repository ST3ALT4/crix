import { expect, test } from "bun:test";
import { inputs, problems } from "../answers";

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
