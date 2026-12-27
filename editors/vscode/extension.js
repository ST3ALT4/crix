// Runs the open answer in crix, shows its page in a tab beside the code, and
// marks the line the page is at.
const vscode = require("vscode");
const { inputs, problems } = require("./answers");
const { start } = require("./crix");

const LANGUAGES = ["c", "cpp", "python", "rust", "go"];
const EXAMPLE = "nums = [2,7,11,15], target = 9";
const STAGES = { harness: "setting up", lsp: "reading the code", compile: "compiling", trace: "running", plan: "planning" };

let memory, output, marker, squiggles, status, lenses; // made once
let crix; // the running program
let html; // its page; undefined until crix sent it
let panel; // the tab
let answer; // { uri, version, input } of the code being shown
let last, lastStep, loaded = false; // what a reloaded page has to be told

const same = (a, b) => a?.toString() === b?.toString();
const isAnswer = (document) => LANGUAGES.includes(document?.languageId);
const shown = () => vscode.workspace.textDocuments.find((d) => same(d.uri, answer?.uri));
// The lines crix speaks of are still those of the document.
const current = (document) => answer && same(document.uri, answer.uri) && document.version === answer.version;

function mark() {
  const { line = 0, text = "" } = lastStep ?? {};
  for (const editor of vscode.window.visibleTextEditors) {
    if (!current(editor.document) || line < 1 || line > editor.document.lineCount) { editor.setDecorations(marker, []); continue; }
    const range = editor.document.lineAt(line - 1).range;
    editor.setDecorations(marker, [{ range, renderOptions: { after: { contentText: text } } }]);
    editor.revealRange(range, vscode.TextEditorRevealType.InCenterIfOutsideViewport);
  }
}

function tellStatus() {
  if (!crix) return status.hide();
  const document = shown();
  status.text = !last || last.type === "stage" ? `$(loading~spin) CRIX: ${STAGES[last?.stage] ?? "starting"}`
    : last.type === "error" ? "$(error) CRIX: did not run"
    : document && !current(document) ? "$(refresh) CRIX: code changed"
    : `$(debug-line-by-line) CRIX: ${lastStep?.line ? `line ${lastStep.line}` : last.function}`;
  status.command = document && last?.type === "result" && !current(document) ? "crix.again" : "crix.show";
  status.tooltip = status.command === "crix.again" ? "Run the changed code" : "Show the CRIX tab";
  status.show();
}

// Under the code: what the compiler said, or where the answer crashed.
function underline() {
  const document = shown();
  if (!document) return;
  const found = last.type === "error" && last.stage === "compile" ? problems(last.message)
    : last.ended?.how === "crashed" && last.ended.line ? [{ line: last.ended.line, column: 0, text: `The answer crashes here: ${last.ended.reason}` }] : [];
  squiggles.set(document.uri, found.filter((p) => p.line >= 1 && p.line <= document.lineCount).map((p) => {
    const line = document.lineAt(p.line - 1);
    const at = p.column ? new vscode.Position(p.line - 1, Math.min(p.column - 1, line.text.length)) : undefined;
    const range = at ? document.getWordRangeAtPosition(at) ?? new vscode.Range(at, line.range.end)
      : new vscode.Range(p.line - 1, line.firstNonWhitespaceCharacterIndex, p.line - 1, line.text.length);
    const d = new vscode.Diagnostic(range, p.text, p.warning ? vscode.DiagnosticSeverity.Warning : vscode.DiagnosticSeverity.Error);
    d.source = "CRIX";
    return d;
  }));
}

const toPage = (m) => { if (panel && loaded) panel.webview.postMessage(m); };

function receive(m) {
  if (m.type === "ready") crix.send({ type: "page" });
  else if (m.type === "page") {
    html = m.html;
    openTab();
  } else if (m.type === "stage" || m.type === "result" || m.type === "error") {
    last = m;
    lastStep = undefined;
    if (m.type !== "stage") underline();
    mark();
    tellStatus();
    toPage(m);
  }
}

async function ended(why, missing) {
  stop();
  output.appendLine(why);
  const setUp = "Open Settings", log = "Show Log";
  const chosen = await vscode.window.showErrorMessage(`CRIX: ${why.split("\n").slice(0, 3).join(" ")}`, ...(missing ? [setUp, log] : [log]));
  if (chosen === setUp) vscode.commands.executeCommand("workbench.action.openSettings", "crix.");
  if (chosen === log) output.show();
}

function openTab() {
  if (panel) return panel.reveal(undefined, true);
  loaded = false;
  const made = panel = vscode.window.createWebviewPanel("crix", "CRIX", { viewColumn: vscode.ViewColumn.Beside, preserveFocus: true },
    { enableScripts: true, retainContextWhenHidden: true, localResourceRoots: [] });
  made.iconPath = new vscode.ThemeIcon("debug-line-by-line");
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
      tellStatus();
    } else if (m.type === "rerun" || m.type === "cancel") crix?.send(m);
  });
  // Its script and styles are in the page itself; nothing may be loaded from outside.
  made.webview.html = html.replace("<head>", () => `<head>
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src data:; font-src data:">`);
}

const key = (uri) => `input ${uri}`;

// Asks for an example input, and remembers it for this file. The file stays as it is.
async function ask(document) {
  const input = await vscode.window.showInputBox({
    title: "CRIX: example input", prompt: "As on LeetCode. To keep it in the file, write it in a comment: input: …",
    placeHolder: EXAMPLE, value: memory.get(key(document.uri)) ?? inputs(document.getText())[0]?.input ?? "", ignoreFocusOut: true,
    validateInput: (v) => (!v.trim() || /\w\s*=/.test(v) ? undefined : `Write it like this: ${EXAMPLE}`),
  });
  if (!input?.trim()) return undefined;
  await memory.update(key(document.uri), input.trim());
  return input.trim();
}

function runDocument(document, input) {
  answer = { uri: document.uri, version: document.version, input };
  last = lastStep = undefined;
  squiggles.clear();
  mark();
  if (!crix) {
    crix = start({ receive, ended, log: (text) => output.appendLine(text) });
    vscode.commands.executeCommand("setContext", "crix.running", true);
  }
  tellStatus();
  crix.send({ type: "run", language: document.languageId, code: document.getText().replace(/\r\n/g, "\n"), input, result: true });
  if (html) openTab();
}

// `input`: from the line above the code that was clicked.
async function run(uri, input) {
  const document = uri instanceof vscode.Uri ? await vscode.workspace.openTextDocument(uri) : vscode.window.activeTextEditor?.document;
  if (!isAnswer(document)) return vscode.window.showWarningMessage("CRIX: open a C, C++, Python, Rust or Go file first.");
  const example = (typeof input === "string" && input) || inputs(document.getText())[0]?.input || memory.get(key(document.uri)) || await ask(document);
  if (example) runDocument(document, example);
}

async function runWithInput() {
  const document = vscode.window.activeTextEditor?.document;
  if (!isAnswer(document)) return run();
  const input = await ask(document);
  if (input) runDocument(document, input);
}

// The changed code, with the input it had. One in a comment may have changed too.
function again() {
  const document = shown();
  if (!document) return run();
  const written = inputs(document.getText()).map((i) => i.input);
  runDocument(document, written.length && !written.includes(answer.input) && answer.input !== memory.get(key(document.uri)) ? written[0] : answer.input);
}

function stop() {
  const old = crix;
  crix = html = last = lastStep = undefined;
  mark();
  squiggles.clear();
  tellStatus();
  vscode.commands.executeCommand("setContext", "crix.running", false);
  old?.stop();
  const tab = panel;
  panel = undefined;
  tab?.dispose();
}

// "Run in CRIX" above each example input.
const provideCodeLenses = (document) => !vscode.workspace.getConfiguration("crix").get("codeLens") ? [] :
  inputs(document.getText()).map(({ line, input }) => new vscode.CodeLens(new vscode.Range(line, 0, line, 0),
    { title: "$(debug-line-by-line) Run in CRIX", command: "crix.run", arguments: [document.uri, input] }));

// A variable's value at the step the page is at.
function provideHover(document, position) {
  if (!current(document) || last?.type !== "result" || !lastStep) return;
  const range = document.getWordRangeAtPosition(position, /[A-Za-z_]\w*/);
  const name = range && document.getText(range);
  const value = last.steps[lastStep.step]?.vars.find((v) => v.name === name && !v.outer);
  if (!value) return;
  const text = value.value.length > 500 ? value.value.slice(0, 500) + "…" : value.value;
  return new vscode.Hover(new vscode.MarkdownString().appendCodeblock(`${name} = ${text}`, document.languageId).appendText("in CRIX, before the marked line runs"), range);
}

function activate(context) {
  memory = context.workspaceState;
  output = vscode.window.createOutputChannel("CRIX");
  squiggles = vscode.languages.createDiagnosticCollection("crix");
  status = vscode.window.createStatusBarItem(vscode.StatusBarAlignment.Left, 0);
  lenses = new vscode.EventEmitter();
  marker = vscode.window.createTextEditorDecorationType({
    isWholeLine: true,
    backgroundColor: new vscode.ThemeColor("editor.stackFrameHighlightBackground"),
    overviewRulerColor: new vscode.ThemeColor("editorInfo.foreground"),
    after: { margin: "0 0 0 2em", color: new vscode.ThemeColor("editorInfo.foreground"), fontStyle: "italic" },
  });
  const commands = { run, runWithInput, again, stop, show: () => (html ? openTab() : output.show()),
    next: () => toPage({ type: "move", by: 1 }), previous: () => toPage({ type: "move", by: -1 }) };
  context.subscriptions.push(output, squiggles, status, lenses, marker,
    ...Object.entries(commands).map(([name, f]) => vscode.commands.registerCommand(`crix.${name}`, f)),
    vscode.languages.registerCodeLensProvider(LANGUAGES, { provideCodeLenses, onDidChangeCodeLenses: lenses.event }),
    vscode.languages.registerHoverProvider(LANGUAGES, { provideHover }),
    vscode.window.onDidChangeVisibleTextEditors(() => { if (lastStep) mark(); }),
    vscode.workspace.onDidChangeConfiguration((e) => { if (e.affectsConfiguration("crix.codeLens")) lenses.fire(); }),
    vscode.workspace.onDidChangeTextDocument(({ document }) => {
      if (!crix || !same(document.uri, answer?.uri) || current(document)) return;
      mark(); // its lines have moved
      squiggles.delete(document.uri);
      tellStatus();
    }),
    vscode.workspace.onDidSaveTextDocument((document) => {
      if (crix && same(document.uri, answer?.uri) && !current(document) && vscode.workspace.getConfiguration("crix").get("runOnSave")) again();
    }));
  return { state: () => ({ running: !!crix, pid: crix?.pid, open: !!panel, loaded, last, lastStep, status: status.text }) }; // for the tests
}

module.exports = { activate, deactivate: stop };
