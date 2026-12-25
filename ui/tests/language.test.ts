import { expect, test } from "bun:test";
import { guessLanguage } from "../src/language";

const EXTENSIONS: Record<string, string> = { c: "c", cpp: "cpp", py: "python", rs: "rust", go: "go" };

test("the examples", async () => {
  const dir = `${import.meta.dir}/../../examples`;
  let n = 0;
  for await (const file of new Bun.Glob("*.{c,cpp,py,rs,go}").scan(dir)) {
    expect(`${file}: ${guessLanguage(await Bun.file(`${dir}/${file}`).text())}`).toBe(`${file}: ${EXTENSIONS[file.split(".").pop()!]}`);
    n++;
  }
  expect(n).toBeGreaterThan(5);
});

test("C or C++", () => {
  expect(guessLanguage("int f(int* a, int n) {\n  return a[0] & n;\n}")).toBe("c");
  expect(guessLanguage("struct ListNode* rev(struct ListNode* head) {\n  return head;\n}")).toBe("c");
  expect(guessLanguage("#include <stdio.h>\nbool f(char * s){ return s; }")).toBe("c");
  expect(guessLanguage("class Solution {\npublic:\n  int f(int n) { return n; }\n};")).toBe("cpp");
  expect(guessLanguage("int f(vector<int>& a) {\n  return a[0];\n}")).toBe("cpp");
  expect(guessLanguage("#include <vector>\nint f(int n) {\n  return n;\n}")).toBe("cpp");
});

test("comments and texts do not count", () => {
  expect(guessLanguage("# func f() in C++ is std::max\ndef f(n):\n    return n // 2")).toBe("python");
  expect(guessLanguage("// std::vector would do\nint f(int n) {\n  return n;\n}")).toBe("c");
  expect(guessLanguage("func f(s string) int {\n\treturn len(s)\n}")).toBe("go");
  expect(guessLanguage("fn f(n: i32) -> i32 { n }")).toBe("rust");
});

test("no guess", () => {
  expect(guessLanguage("")).toBeUndefined();
  expect(guessLanguage("x")).toBeUndefined();
  expect(guessLanguage("class Solution {\n  public int[] f(int[] a) {\n    return a;\n  }\n}")).toBeUndefined();
  expect(guessLanguage("var f = function(a) {\n  return a;\n};")).toBeUndefined();
});
