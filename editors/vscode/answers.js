// What an answer's text and crix's messages say. No VS Code in here.

// Example inputs in comments, as crix finds them: "// input: nums = [1,2]", "# input: ...".
function inputs(code) {
  return code.split("\n").flatMap((text, line) => {
    const found = /^[ \t]*(?:\/\/|#)[ \t]*[Ii]nput:(.*)$/.exec(text.replace(/\r$/, ""));
    return found && found[1].trim() ? [{ line, input: found[1].trim() }] : [];
  });
}

// The places a compiler complained about: { line, column } from 1, column 0 = the whole line.
function problems(message) {
  const out = [];
  const lines = message.split("\n");
  lines.forEach((text, i) => {
    const rust = /^\s*--> line (\d+):(\d+)/.exec(text);
    const what = rust && /^(error|warning)(?:\[\w+\])?: (.*)/.exec(lines[i - 1] ?? "");
    if (what) out.push({ line: +rust[1], column: +rust[2], warning: what[1] === "warning", text: what[2] });
    const other = /^line (\d+)(?::(\d+))?: (?:(?:fatal )?(error|warning|note): )?(.*)/.exec(text);
    if (other && other[3] !== "note") out.push({ line: +other[1], column: +(other[2] ?? 0), warning: other[3] === "warning", text: other[4] });
  });
  return out;
}

// Whether the code is a program of its own, which reads stdin, not a function to call: as crix decides it.
function isProgram(code, language) {
  if (inputs(code).length) return false;
  if (language === "python") {
    const bare = code.replace(/("""|''')[\s\S]*?\1/g, "").replace(/#.*/g, "");
    return bare.split("\n").some((l) => /^(?:for|while|if|with|try|print)\b/.test(l)
      || (/^\w/.test(l) && !/^(?:import|from|def|class|async)\b/.test(l) && (/^\w+ *[(.]/.test(l) || /\b(?:input|stdin)\b/.test(l))));
  }
  const bare = code.replace(/\/\*[\s\S]*?\*\/|\/\/.*/g, "");
  return (language === "go" ? /\bfunc\s+main\s*\(/ : language === "rust" ? /\bfn\s+main\s*\(/ : /\bmain\s*\([^)]*\)\s*\{/).test(bare);
}

// The comment lines after "// stdin:", or undefined if there is none.
function stdinInComment(code) {
  // The same mark on each line: "#include" after "//" lines is code.
  const m = /^[ \t]*(\/\/|#)[ \t]*[Ss]tdin:(.*)((?:\n[ \t]*\1.*)*)/m.exec(code.replace(/\r\n/g, "\n"));
  if (!m) return undefined;
  const rest = m[3].split("\n").slice(1).map((l) => l.replace(/^[ \t]*(?:\/\/|#) ?/, ""));
  return [m[2].trim(), ...rest].filter((l, i) => i || l).map((l) => l + "\n").join("");
}

const EXTENSIONS = { c: "c", h: "c", cpp: "cpp", cc: "cpp", cxx: "cpp", py: "python", rs: "rust", go: "go" };
const languageOf = (file) => EXTENSIONS[/\.(\w+)$/.exec(file)?.[1]];

// Among the files beside an answer: the slow answer to compare it with, and the program that prints inputs.
function helpers(name, files) {
  const base = name.replace(/\.\w+$/, "");
  const find = (words) => {
    const code = files.filter((f) => f !== name && languageOf(f));
    const named = (test) => code.find((f) => test(f.replace(/\.\w+$/, "").toLowerCase()));
    return named((f) => words.some((w) => [`${base}_${w}`, `${base}-${w}`, `${base}.${w}`].some((n) => n.toLowerCase() === f))) ?? named((f) => words.includes(f));
  };
  return { reference: find(["brute", "slow", "reference", "ref"]), generator: find(["gen", "generator"]) };
}

// What `crix --doctor` tells to type, if something is missing.
const installCommands = (text) => text.split("\n").filter((l) => l.startsWith("  $ ")).map((l) => l.slice(4));

// Whether version `a` came before `b`: "0.9.1" before "0.10.0".
function older(a, b) {
  const [x, y] = [a, b].map((v) => v.split(".").map((n) => parseInt(n) || 0));
  const at = y.findIndex((n, i) => n !== (x[i] ?? 0));
  return at >= 0 && (x[at] ?? 0) < y[at];
}

module.exports = { older, inputs, problems, isProgram, stdinInComment, languageOf, helpers, installCommands };
