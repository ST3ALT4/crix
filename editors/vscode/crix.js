// The crix program: where it is, starting it, and its messages (docs/PROTOCOL.md).
// On Windows it is a Linux program in WSL. The extension for a system brings it along in
// program/: on Linux as it is, for Windows packed, to be put into WSL.
const vscode = require("vscode");
const { execFile, spawn } = require("child_process");
const fs = require("fs");
const os = require("os");
const path = require("path");
const { older } = require("./answers");

const windows = process.platform === "win32";
const setting = (name) => vscode.workspace.getConfiguration("crix").get(name);

// Where install.sh puts it.
const installed = ".local/share/crix/bin/crix";

const program = path.join(__dirname, "program");
const bundled = path.join(program, "bin", "crix");
const packed = () => windows && fs.existsSync(program) && fs.readdirSync(program).find((f) => f.endsWith(".tar.gz"));
const comesAlong = () => fs.existsSync(bundled) || !!packed();

// How a command in WSL begins, in the home folder there.
function wslArguments() {
  const distribution = setting("wslDistribution");
  return [...(distribution ? ["--distribution", distribution] : []), "--cd", "~"];
}

// The command line, and what to call it in an error.
function command(args = ["--serve", "--stdio", ...setting("arguments")]) {
  const set = setting("path");
  if (windows) {
    // A login shell: it knows where the user's compilers are.
    return { name: `${set || "crix"} in WSL`, file: "wsl.exe",
      args: [...wslArguments(), "--exec", "bash", "-lc",
        `p=$1; shift; case $p in "~/"*) p=$HOME/\${p#"~/"};; crix) [ -x "$HOME/${installed}" ] && p=$HOME/${installed};; esac; exec "$p" "$@"`, "crix", set || "crix", ...args] };
  }
  const built = path.join(fs.realpathSync(__dirname), "..", "..", "build", "crix");
  const ready = path.join(os.homedir(), installed);
  const file = set ? set.replace(/^~(?=\/)/, os.homedir()) : [built, bundled, ready].find((f) => fs.existsSync(f)) ?? "crix";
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

// { code, text, errors } of a command that ends by itself; the code is a word if it could not start.
const outcome = (file, args, timeout = 60000) => new Promise((resolve) =>
  execFile(file, args, { cwd: os.homedir(), env: { ...process.env, WSL_UTF8: "1" }, windowsHide: true, timeout },
    (error, text, errors) => resolve({ code: error ? error.code ?? 1 : 0, text, errors })));

// What `crix --doctor` says about a language; undefined if crix cannot be run.
async function doctor(language) {
  const { file, args } = command([`--doctor=${language}`]);
  const { code, text } = await outcome(file, args);
  return typeof code === "string" || code >= 126 ? undefined : { ready: !code, text };
}

// Whether there is a Linux to run in: always, except on a Windows without WSL.
const hasLinux = async () => !windows || (await outcome("wsl.exe", [...wslArguments(), "--exec", "true"])).code === 0;

const versionIn = (text) => /crix (\d+(?:\.\d+)+)/.exec(text)?.[1] ?? "0.0.0";

// Puts the packed program into WSL, unless one as new is there. "", or what went wrong.
async function unpack(again) {
  if (!packed() || setting("path")) return "";
  const { file, args } = command(["--version"]);
  if (!again && !older(versionIn((await outcome(file, args)).text), require("./package.json").version)) return "";
  const done = await outcome("wsl.exe", [...wslArguments(), "--exec", "bash", "-lc",
    'from=$(wslpath "$1") && CRIX_RELEASE="file://$from" bash "$(wslpath "$2")"', "crix", program, path.join(__dirname, "install.sh")], 300000);
  return done.code === 0 ? "" : done.errors.trim() || done.text.trim() || "it could not be put into WSL.";
}

// A terminal where CRIX and its tools are, or will be.
function terminal(name) {
  return vscode.window.createTerminal(windows ? { name, shellPath: "wsl.exe", shellArgs: wslArguments() } : { name });
}

// Runs commands in a terminal, where they can be watched and ask for a password. It closes
// if all of them work; done once it is closed.
function inTerminal(name, commands, made = terminal(name)) {
  made.show();
  made.sendText([...commands, "exit"].join(" && "));
  return new Promise((resolve) => {
    const listening = vscode.window.onDidCloseTerminal((t) => {
      if (t !== made) return;
      listening.dispose();
      resolve();
    });
  });
}

// Windows installs WSL by itself; it asks for the administrator.
const installLinux = () => inTerminal("Install WSL", ["wsl --install"], vscode.window.createTerminal({ name: "Install WSL", shellPath: "cmd.exe" }));

// Downloads the newest release into the home folder.
function install() {
  const script = [path.join(__dirname, "install.sh"), path.join(fs.realpathSync(__dirname), "..", "..", "install.sh")].find((f) => fs.existsSync(f));
  const quoted = `'${script.replace(/'/g, "'\\''")}'`;
  return inTerminal("Install CRIX", [windows ? `bash "$(wslpath ${quoted})"` : `bash ${quoted}`]);
}

module.exports = { start, doctor, install, inTerminal, hasLinux, installLinux, unpack, comesAlong, windows };
