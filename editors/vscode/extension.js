// Runs the open answer in crix, shows its page in a tab beside the code, and
// marks the line the page is at.
const vscode = require("vscode");
const path = require("path");
const { helpers, inputs, installCommands, isProgram, languageOf, older, problems, stdinInComment } = require("./answers");
const { doctor, install, start, terminal } = require("./crix");

const LANGUAGES = ["c", "cpp", "python", "rust", "go"];
const EXAMPLE = "nums = [2,7,11,15], target = 9";
const STAGES = { check: "looking for a failing input", harness: "setting up", lsp: "reading the code", compile: "compiling", trace: "running", plan: "planning" };

let folder, memory, output, marker, squiggles, status, lenses; // made once
let crix; // the running program
let html; // its page; undefined until crix sent it
let panel; // the tab
let answer; // { uri, version, input or stdin } of the code being shown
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
    : last.check?.line ? [{ line: last.check.line, column: 0, text: `CRIX found an input on which this fails: ${last.check.reason}` }]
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
  if (m.type === "ready") {
    crix.send({ type: "page" });
    checkVersion(m.version ?? "0.0.0"); // the first ones did not say
  } else if (m.type === "page") {
    html = m.html;
    openTab();
  } else if (m.type === "stage" || m.type === "result" || m.type === "error") {
    last = m;
    lastStep = undefined;
    if (m.type !== "stage") underline();
    if (m.type === "error" && ["trace", "check", "compile"].includes(m.stage)) checkTools();
    mark();
    tellStatus();
    toPage(m);
  }
}

async function ended(why, missing) {
  stop();
  output.appendLine(why);
  const get = "Install CRIX", setUp = "Open Settings", log = "Show Log";
  const chosen = await vscode.window.showErrorMessage(`CRIX: ${why.split("\n").slice(0, 3).join(" ")}`, ...(missing ? [get, setUp, log] : [log]));
  if (chosen === get) install();
  if (chosen === setUp) vscode.commands.executeCommand("workbench.action.openSettings", "crix.");
  if (chosen === log) output.show();
}

// VS Code updates this extension by itself, but not the program. Tells once.
let toldVersion = false;
async function checkVersion(version) {
  const mine = require("./package.json").version;
  output.appendLine(`crix ${version}, extension ${mine}`);
  if (toldVersion || !older(version, mine)) return;
  toldVersion = true;
  const own = vscode.workspace.getConfiguration("crix").get("path"); // a build of the user's: theirs to update
  if (await vscode.window.showWarningMessage(`CRIX: the program is version ${version}, this extension ${mine}. They may not work together.`, ...(own ? [] : ["Update CRIX"]))) install();
}

// Are the compiler and the debugger there? Tells once, and only if not, unless `asked`.
let checked = new Set();
async function checkTools(asked) {
  const document = shown() ?? vscode.window.activeTextEditor?.document;
  const language = isAnswer(document) ? document.languageId : "cpp";
  if (!asked && checked.has(language)) return;
  checked.add(language);
  const found = await doctor(language);
  if (!found) {
    if (asked && await vscode.window.showWarningMessage("CRIX is not installed.", "Install CRIX")) install();
    return;
  }
  output.appendLine(found.text);
  if (found.ready) {
    if (asked) vscode.window.showInformationMessage("CRIX: everything is installed.");
    return;
  }
  const commands = installCommands(found.text), open = "Install in Terminal", log = "Show Details";
  const chosen = await vscode.window.showWarningMessage(`CRIX: ${found.text.split("\n").find((l) => /missing|not installed|not allowed/.test(l)) ?? "something is missing"}.`,
    ...(commands.length ? [open, log] : [log]));
  if (chosen === log) output.show();
  if (chosen !== open) return;
  const t = terminal("CRIX tools");
  t.show();
  t.sendText(commands.join(" && "), false); // the user reads it, and presses Enter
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
    } else if (m.type === "check") checkAgain(m);
    else if (m.type === "rerun" || m.type === "cancel") crix?.send(m);
  });
  // Its script and styles are in the page itself; nothing may be loaded from outside.
  made.webview.html = html.replace("<head>", () => `<head>
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src data:; font-src data:">`);
}

const key = (uri) => `input ${uri}`;
const referenceKey = (uri) => `reference ${uri}`;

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

const beside = (document, name) => vscode.Uri.joinPath(document.uri, "..", name);
const nameOf = (document) => path.posix.basename(document.uri.path);
async function read(uri) {
  const open = vscode.workspace.textDocuments.find((d) => same(d.uri, uri)); // unsaved changes count
  if (open) return open.getText();
  try { return new TextDecoder().decode(await vscode.workspace.fs.readFile(uri)); } catch { return undefined; }
}

// What a program reads: its "stdin:" comment, or the file "name.in" beside it. Undefined if the user has to write that first.
async function stdinOf(document) {
  const name = nameOf(document).replace(/\.\w+$/, "") + ".in", uri = beside(document, name);
  const text = stdinInComment(document.getText()) ?? (document.isUntitled ? undefined : await read(uri));
  if (text !== undefined) return text;
  if (!/\b(?:cin|scanf|gets|getline|getchar|input|stdin|Scan\w*|read_line)\b/.test(document.getText())) return ""; // Project Euler
  const make = `Create ${name}`;
  const chosen = await vscode.window.showInformationMessage(`CRIX: what does this program read? Put the example input in a file ${name} beside it, or after a comment "stdin:".`,
    ...(document.isUntitled ? [] : [make]), "It Reads Nothing");
  if (chosen === "It Reads Nothing") return "";
  if (chosen !== make) return undefined;
  await vscode.workspace.fs.writeFile(uri, new Uint8Array());
  await vscode.window.showTextDocument(uri, { viewColumn: vscode.ViewColumn.Beside });
  return undefined;
}

// Asks for a slow answer to compare with, and remembers it for this file. null = compare with none; undefined if the user backs out.
async function pickReference(document) {
  const pick = "$(file-code) Compare with a slow answer that is right…", crash = "$(zap) Only look for crashes and endless loops";
  const chosen = await vscode.window.showQuickPick([{ label: pick, detail: `Finds wrong outputs. CRIX takes a file like ${nameOf(document).replace(/(\.\w+)$/, "_brute$1")} by itself.` }, { label: crash }],
    { title: "CRIX: why does it fail?", ignoreFocusOut: true });
  if (chosen?.label === crash) return null;
  const [file] = chosen ? await vscode.window.showOpenDialog({ title: "A slow answer that is surely right", filters: { Answers: ["c", "cpp", "cc", "py", "rs", "go"] } }) ?? [] : [];
  if (file) await memory.update(referenceKey(document.uri), file.toString());
  return file;
}

// The slow answer, and the program that makes inputs, for a `check`. Undefined if the user backs out.
async function compareWith(document) {
  const load = async (uri) => ({ language: languageOf(uri.path), code: (await read(uri) ?? "").replace(/\r\n/g, "\n") });
  const files = document.isUntitled ? [] : (await vscode.workspace.fs.readDirectory(beside(document, "."))).map(([name]) => name);
  const { reference, generator } = helpers(nameOf(document), files);
  const kept = memory.get(referenceKey(document.uri)), remembered = kept && vscode.Uri.parse(kept);
  const slow = reference ? beside(document, reference) : remembered && await read(remembered) !== undefined ? remembered : await pickReference(document);
  if (slow === undefined) return undefined;
  return { ...(generator && { generator: await load(beside(document, generator)) }), ...(slow && { reference: await load(slow) }) };
}

// The answer at `uri`, or the open one; undefined, and the user is told, if it is none.
async function answerAt(uri) {
  const document = uri instanceof vscode.Uri ? await vscode.workspace.openTextDocument(uri) : vscode.window.activeTextEditor?.document;
  if (isAnswer(document)) return document;
  vscode.window.showWarningMessage("CRIX: open a C, C++, Python, Rust or Go file first.");
}

// Looks for a small input on which the open answer fails, and shows that run.
async function check(uri) {
  const document = await answerAt(uri);
  if (!document) return;
  const example = await exampleOf(document);
  const more = example && await compareWith(document);
  if (more) runDocument(document, example, { type: "check", ...more });
}

// From the page: of the code it shows.
async function checkAgain(m) {
  const document = shown();
  if (!document || !current(document) || m.strict || m.any_order) return crix?.send(m); // crix has the slow answer already
  const more = await compareWith(document);
  if (more) crix?.send({ ...m, ...more });
  else if (last) toPage(last); // it waits for an answer
}

function runDocument(document, example, message = { type: "run" }) {
  answer = { uri: document.uri, version: document.version, ...example };
  last = lastStep = undefined;
  squiggles.clear();
  mark();
  if (!crix) {
    crix = start({ receive, ended, log: (text) => output.appendLine(text) });
    vscode.commands.executeCommand("setContext", "crix.running", true);
  }
  tellStatus();
  crix.send({ language: document.languageId, code: document.getText().replace(/\r\n/g, "\n"), ...example, result: true, ...message });
  if (html) openTab();
}

// { input } or { stdin }; undefined if the user has to write it first.
async function exampleOf(document, given) {
  if (isProgram(document.getText(), document.languageId)) {
    const stdin = await stdinOf(document);
    return stdin === undefined ? undefined : { stdin: stdin.replace(/\r\n/g, "\n") };
  }
  const input = given || inputs(document.getText())[0]?.input || memory.get(key(document.uri)) || await ask(document);
  return input && { input };
}

// `input`: from the line above the code that was clicked.
async function run(uri, input) {
  const document = await answerAt(uri);
  if (!document) return;
  const example = await exampleOf(document, typeof input === "string" && input);
  if (example) runDocument(document, example);
}

// An answer with a bug to try CRIX on: a new file, not one in the user's folder.
async function example() {
  const content = await read(vscode.Uri.joinPath(folder, "guide", "example.py"));
  await vscode.window.showTextDocument(await vscode.workspace.openTextDocument({ language: "python", content }), vscode.ViewColumn.One);
}

async function runWithInput() {
  const document = vscode.window.activeTextEditor?.document;
  if (!isAnswer(document) || isProgram(document.getText(), document.languageId)) return run();
  const input = await ask(document);
  if (input) runDocument(document, { input });
}

// The changed code, with the input it had. One in a comment may have changed too.
function again() {
  const document = shown();
  if (!document) return run();
  if (answer.stdin !== undefined) return run(document.uri);
  const written = inputs(document.getText()).map((i) => i.input);
  runDocument(document, { input: written.length && !written.includes(answer.input) && answer.input !== memory.get(key(document.uri)) ? written[0] : answer.input });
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
  (isProgram(document.getText(), document.languageId) ? [{ line: 0 }] : inputs(document.getText())).flatMap(({ line, input }) => {
    const range = new vscode.Range(line, 0, line, 0);
    return [new vscode.CodeLens(range, { title: "$(debug-line-by-line) Run in CRIX", command: "crix.run", arguments: [document.uri, input] }),
      new vscode.CodeLens(range, { title: "Why does it fail?", command: "crix.check", arguments: [document.uri] })];
  });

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
  folder = context.extensionUri;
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
  const commands = { run, check, install, example, doctor: () => checkTools(true), runWithInput, again, stop, show: () => (html ? openTab() : output.show()),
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
