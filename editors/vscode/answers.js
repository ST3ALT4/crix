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

// The tools it says are missing: ["clangd", "lldb"].
const missingTools = (text) => [...new Set([...(/^Sandbox: bwrap is not installed/m.test(text) ? ["bubblewrap"] : []),
  ...[...text.matchAll(/^[\w +]+: missing ([\w, -]+?)(?: \(|$)/gm)].flatMap((m) => m[1].split(", ").map((t) => ({ "lldb-dap": "lldb", dlv: "delve", rustc: "rust" })[t] ?? t))])];

const WHAT_FOR = {
  bubblewrap: "a safe box: your code cannot touch your files or the network while it runs", clang: "the compiler. If you have GCC, it stays as it is; CRIX needs this one, because its debugger reads what clang builds without mistakes",
  clangd: "reads your code, so CRIX knows its functions and variables", lldb: "the debugger: it goes through your code step by step",
  python3: "runs Python", debugpy: "the debugger for Python", rust: "the compiler", go: "the compiler", delve: "the debugger for Go",
};

// How to install what is missing, for someone who has never used a terminal. Markdown.
function setupGuide({ system, wsl, language, tools = [], commands = [] }) {
  if (system === "windows" && !wsl) return `# Set up CRIX on Windows

CRIX needs **WSL**, a part of Windows that runs Linux programs. Microsoft makes it, it is free, and your files and programs stay as they are. You set it up once, and never have to open it to use CRIX.

1. Click **Start**, type \`PowerShell\`, right-click it and choose **Run as administrator**.
2. Copy this line, paste it there with a right-click, and press **Enter**:

   \`\`\`
   wsl --install
   \`\`\`
3. **Restart your computer** when it is done.
4. A window called **Ubuntu** opens by itself (if not, find it in Start). Choose a name and a password. Nothing appears while you type the password: that is normal. Remember it: you need it for the next step.
5. Open your code in VS Code again and click **Run in CRIX**. CRIX does the rest, and tells you if a compiler is missing.

**If it says that virtualization is off,** your computer has it, but it is turned off in its start-up settings: see https://aka.ms/enablevirtualization

**Needed:** Windows 11, or Windows 10 version 2004 or newer. More from Microsoft: https://learn.microsoft.com/windows/wsl/install
`;
  const open = { windows: "Click **Start**, type `Ubuntu` and open it. A black window appears: that is the terminal.",
    mac: "Press `Cmd+Space`, type `Terminal` and press **Enter**.", linux: "In VS Code, choose **Terminal → New Terminal** from the menu." }[system];
  const xcode = commands.some((c) => c.startsWith("xcode-select")), brew = commands.some((c) => c.startsWith("brew "));
  return `# Set up ${language} for CRIX

${tools.length ? `CRIX looked for what it needs to run ${language}. This is not there yet:

${tools.map((t) => `- **${t}**${WHAT_FOR[t] ? `: ${WHAT_FOR[t]}` : ""}`).join("\n")}

What you have already is used as it is, and nothing is replaced.${system === "windows" ? " Compilers that you have on Windows, such as MinGW or Visual Studio, do not count here: CRIX uses those inside Ubuntu (WSL)." : ""}`
    : "Everything is installed, but your system does not let programs make a sandbox. These commands allow it for `bwrap`, the program CRIX uses, with the rules that Ubuntu itself wrote for it."}

1. ${open}
2. Copy these lines, paste them there${system === "windows" ? " with a right-click" : ""}, and press **Enter**:

   \`\`\`bash
${commands.map((c) => `   ${c}`).join("\n")}
   \`\`\`
${commands.some((c) => c.startsWith("sudo ")) ? `   It asks for your password${system === "windows" ? ", the one you chose for Ubuntu" : ""}. Nothing appears while you type it: that is normal.\n` : ""}${xcode ? "   A window opens. Click **Install** and wait until it is done, which can take ten minutes or more. This gives you Apple's clang, debugger and Python.\n" : ""}${brew ? "   `brew` is Homebrew. If your Mac does not know it, get it first from https://brew.sh\n" : ""}3. Come back here and click **Check Again**, or just run your code again.
${system === "mac" ? "\nThe first time code runs step by step, macOS may ask for your password to allow debugging. That is normal too.\n" : ""}
**Rather not?** Click **Install for Me** in the message, and CRIX runs these same lines in a terminal where you can watch.
`;
}

// Whether version `a` came before `b`: "0.9.1" before "0.10.0".
function older(a, b) {
  const [x, y] = [a, b].map((v) => v.split(".").map((n) => parseInt(n) || 0));
  const at = y.findIndex((n, i) => n !== (x[i] ?? 0));
  return at >= 0 && (x[at] ?? 0) < y[at];
}

module.exports = { older, inputs, problems, isProgram, stdinInComment, languageOf, helpers, installCommands, missingTools, setupGuide };
