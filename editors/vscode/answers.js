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

module.exports = { inputs, problems };
