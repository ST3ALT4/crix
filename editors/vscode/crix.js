// The crix program: where it is, starting it, and its messages (docs/PROTOCOL.md).
// On Windows it is a Linux program in WSL.
const vscode = require("vscode");
const { spawn } = require("child_process");
const fs = require("fs");
const os = require("os");
const path = require("path");

const windows = process.platform === "win32";
const setting = (name) => vscode.workspace.getConfiguration("crix").get(name);

// The command line, and what to call it in an error.
function command() {
  const args = ["--serve", "--stdio", ...setting("arguments")];
  const set = setting("path");
  if (windows) {
    const distribution = setting("wslDistribution");
    // A login shell: it knows where the user's compilers are.
    return { name: `${set || "crix"} in WSL`, file: "wsl.exe",
      args: [...(distribution ? ["--distribution", distribution] : []), "--cd", "~", "--exec", "bash", "-lc",
        'p=$1; shift; case $p in "~/"*) p=$HOME/${p#"~/"};; esac; exec "$p" "$@"', "crix", set || "crix", ...args] };
  }
  const built = path.join(fs.realpathSync(__dirname), "..", "..", "build", "crix");
  const file = set ? set.replace(/^~(?=\/)/, os.homedir()) : fs.existsSync(built) ? built : "crix";
  return { name: file, file, args };
}

// Calls receive(message) for each message and ended(why, missing) once, unless stop() came first.
function start({ receive, ended, log }) {
  const { name, file, args } = command();
  log(`Starting ${name}`);
  const child = spawn(file, args, { cwd: os.homedir(), env: { ...process.env, WSL_UTF8: "1" }, windowsHide: true });
  let errors = "", partial = [], over = false;
  const end = (why, missing = false) => {
    if (over) return;
    over = true;
    ended(why, missing);
  };
  child.on("error", (e) => {
    if (e.code !== "ENOENT") end(e.message);
    else if (windows) end("CRIX runs in WSL2 on Windows, and WSL is not installed. Run \"wsl --install\" in a terminal and restart.", true);
    else end(`cannot find "${name}".`, true);
  });
  child.on("close", (code) => {
    if (code === 127 || code === 126) end(`cannot run "${name}".`, true);
    else end(errors.trim() || "crix stopped.");
  });
  child.stdin.on("error", () => {}); // "close" follows
  child.stderr.setEncoding("utf8");
  child.stderr.on("data", (d) => {
    errors = (errors + d).slice(-4000);
    log(d.trimEnd());
  });
  child.stdout.setEncoding("utf8");
  child.stdout.on("data", (d) => { // a result is megabytes, in many pieces
    const lines = d.split("\n");
    partial.push(lines[0]);
    for (const line of lines.slice(1)) {
      const whole = partial.join("");
      partial = [line];
      if (over || !whole) continue;
      let m;
      try { m = JSON.parse(whole); } catch { log(whole); continue; } // a login shell may greet
      receive(m);
    }
  });
  return {
    pid: child.pid,
    send: (m) => { if (child.stdin.writable) child.stdin.write(JSON.stringify(m) + "\n"); },
    stop: () => { over = true; child.stdin.end(); }, // it stops its own children and leaves
  };
}

module.exports = { start };
