// Drives `crix --serve --stdio`: sends it the open answer, shows its page in a
// tab beside the code and marks the line the page is at. Messages: docs/PROTOCOL.md.
const vscode = require("vscode");
const { spawn } = require("child_process");
const fs = require("fs");
const http = require("http");
const os = require("os");
const path = require("path");

const LANGUAGES = ["c", "cpp", "python", "rust", "go"];

let crix; // the running process: { child, page: Promise<html> }
let panel; // the tab
let answer; // uri of the file being shown
let last = "", lastStep = null, loaded = false; // what a reloaded page has to be told
let marker;

function executable() {
  const set = vscode.workspace.getConfiguration("crix").get("path");
  if (set) return set.replace(/^~(?=\/)/, os.homedir());
  const built = path.join(fs.realpathSync(__dirname), "..", "..", "build", "crix");
  return fs.existsSync(built) ? built : "crix";
}

function clear() {
  for (const editor of vscode.window.visibleTextEditors) editor.setDecorations(marker, []);
}

function mark() {
  const { line = 0, text = "" } = lastStep ?? {};
  for (const editor of vscode.window.visibleTextEditors) {
    const here = answer && editor.document.uri.toString() === answer.toString() && line >= 1 && line <= editor.document.lineCount;
    if (!here) { editor.setDecorations(marker, []); continue; }
    const range = editor.document.lineAt(line - 1).range;
    editor.setDecorations(marker, [{ range, renderOptions: { after: { contentText: text } } }]);
    editor.revealRange(range, vscode.TextEditorRevealType.InCenterIfOutsideViewport);
  }
}

const toPage = (m) => { if (panel && loaded) panel.webview.postMessage(m); };
const toCrix = (m) => { if (crix?.child.stdin.writable) crix.child.stdin.write(JSON.stringify(m) + "\n"); };

const download = (url) => new Promise((ok, no) => {
  http.get(url, (r) => {
    let body = "";
    r.setEncoding("utf8");
    r.on("data", (d) => (body += d));
    r.on("end", () => (r.statusCode === 200 ? ok(body) : no(new Error(body))));
  }).on("error", no);
});

function start() {
  const command = executable();
  const args = ["--serve", "--stdio", ...vscode.workspace.getConfiguration("crix").get("arguments")];
  const child = spawn(command, args, { cwd: os.homedir() });
  const run = { child };
  let errors = "", partial = [], ready;
  run.page = new Promise((ok, no) => { ready = { ok, no }; });
  run.page.catch(() => {}); // told by failed()
  const failed = (text) => {
    ready.no(new Error(text));
    if (crix !== run) return; // stopped by us
    stop();
    vscode.window.showErrorMessage(`CRIX: ${text}`);
  };
  child.on("error", (e) => failed(e.code === "ENOENT"
    ? `cannot run "${command}". Build CRIX, or set "crix.path" in the settings.` : e.message));
  child.on("exit", () => failed(errors.trim().split("\n").slice(-5).join("\n") || "crix stopped."));
  child.stdin.on("error", () => {}); // "exit" follows
  child.stderr.on("data", (d) => (errors = (errors + d).slice(-4000)));
  child.stdout.setEncoding("utf8");
  child.stdout.on("data", (d) => { // a result is megabytes, in many pieces
    const lines = d.split("\n");
    partial.push(lines[0]);
    for (const line of lines.slice(1)) {
      const whole = partial.join("");
      partial = [line];
      if (crix === run && whole) receive(JSON.parse(whole), ready);
    }
  });
  return run;
}

function receive(m, ready) {
  if (m.type === "ready") download(m.url).then(ready.ok, ready.no);
  else if (m.type === "stage" || m.type === "result" || m.type === "error") {
    last = m;
    lastStep = null;
    if (m.type === "error") clear();
    toPage(m);
  }
}

function openTab() {
  if (panel) return panel.reveal(undefined, true);
  loaded = false;
  const made = panel = vscode.window.createWebviewPanel("crix", "CRIX", { viewColumn: vscode.ViewColumn.Beside, preserveFocus: true },
    { enableScripts: true, retainContextWhenHidden: true, localResourceRoots: [] });
  made.onDidDispose(() => { if (panel === made) { panel = undefined; stop(); } });
  made.webview.onDidReceiveMessage((m) => {
    if (m.type === "open") {
      loaded = true;
      toPage({ type: "hello", editor: true });
      if (last) toPage(last);
      if (lastStep) toPage(lastStep);
    } else if (m.type === "step") {
      if (m.run !== last?.run) return; // about older code
      lastStep = m;
      mark();
    } else if (m.type === "rerun" || m.type === "cancel") toCrix(m);
  });
}

async function run() {
  const document = vscode.window.activeTextEditor?.document;
  if (!document || !LANGUAGES.includes(document.languageId))
    return vscode.window.showWarningMessage("CRIX: open a C, C++, Python, Rust or Go file first.");
  clear();
  answer = document.uri;
  lastStep = null;
  last = "";
  const fresh = !crix;
  if (fresh) crix = start();
  vscode.commands.executeCommand("setContext", "crix.running", true);
  const current = crix;
  toCrix({ type: "run", language: document.languageId, code: document.getText().replace(/\r\n/g, "\n"), result: true });
  let page;
  try { page = await current.page; } catch { return; }
  if (crix !== current) return;
  openTab();
  if (!fresh && loaded) return;
  // Its script and styles are in the page itself; nothing may be loaded from outside.
  panel.webview.html = page.replace("<head>", () => `<head>
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src data:; font-src data:">`);
}

function stop() {
  const old = crix;
  crix = undefined;
  last = "";
  lastStep = null;
  clear();
  vscode.commands.executeCommand("setContext", "crix.running", false);
  if (old) old.child.stdin.end(); // it stops its own children and leaves
  const tab = panel;
  panel = undefined;
  tab?.dispose();
}

function activate(context) {
  marker = vscode.window.createTextEditorDecorationType({
    isWholeLine: true,
    backgroundColor: new vscode.ThemeColor("editor.stackFrameHighlightBackground"),
    overviewRulerColor: new vscode.ThemeColor("editorInfo.foreground"),
    after: { margin: "0 0 0 2em", color: new vscode.ThemeColor("editorInfo.foreground"), fontStyle: "italic" },
  });
  context.subscriptions.push(marker,
    vscode.commands.registerCommand("crix.run", run),
    vscode.commands.registerCommand("crix.next", () => toPage({ type: "move", by: 1 })),
    vscode.commands.registerCommand("crix.previous", () => toPage({ type: "move", by: -1 })),
    vscode.commands.registerCommand("crix.stop", stop),
    vscode.window.onDidChangeVisibleTextEditors(() => { if (lastStep) mark(); }));
  return { state: () => ({ running: !!crix, pid: crix?.child.pid, open: !!panel, loaded, last, lastStep }) }; // for the tests
}

module.exports = { activate, deactivate: stop };
