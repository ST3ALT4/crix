// Getting ready: is what CRIX needs for a language there? If not, a note says what is
// missing, how to install it, and offers to do it.
const vscode = require("vscode");
const { installCommands, missingTools, setupGuide } = require("./answers");
const { comesAlong, doctor, hasLinux, inTerminal, install, installLinux, unpack, windows } = require("./crix");

const NAMES = { c: "C", cpp: "C++", python: "Python", rust: "Rust", go: "Go" };
const HOW = "Show Me How", DO = "Install for Me", AGAIN = "Check Again", ANYWAY = "Run Anyway";
const WAITING = "waiting for WSL";

const ready = new Set(); // languages whose tools are known to be there
let busy = false; // one at a time
let memory, folder, output, stop; // given by the extension

function init(given) {
  ({ memory, folder, output, stop } = given);
  if (windows && memory.get(WAITING)) welcomeBack();
}

const during = (title, work) => vscode.window.withProgress({ location: vscode.ProgressLocation.Notification, title: `CRIX: ${title}` }, () => work);

function failed(why) {
  output.appendLine(why);
  vscode.window.showErrorMessage(`CRIX: ${why.split("\n")[0]}`, "Show Log").then((log) => log && output.show());
  return false;
}

// The guide as a page beside the code.
async function show(text) {
  const file = vscode.Uri.joinPath(folder, "Set up CRIX.md");
  await vscode.workspace.fs.createDirectory(folder);
  await vscode.workspace.fs.writeFile(file, new TextEncoder().encode(text));
  try { await vscode.commands.executeCommand("markdown.showPreviewToSide", file); } catch { await vscode.window.showTextDocument(file, vscode.ViewColumn.Beside); }
}

function closeGuide() {
  const tabs = vscode.window.tabGroups.all.flatMap((g) => g.tabs).filter((t) => t.label.endsWith("Set up CRIX.md"));
  if (tabs.length) vscode.window.tabGroups.close(tabs, true);
}

// Says what is missing until it is there (true), or the user leaves it (false), or runs without (undefined).
async function offer({ note, guide, doIt, there, waits = "installing in the terminal. It goes on by itself after that…", anyway = false }) {
  let text = note, shown = false;
  for (;;) {
    const chosen = await vscode.window.showWarningMessage(text, ...(shown ? [AGAIN, DO] : [HOW, DO]), ...(anyway ? [ANYWAY] : []));
    if (chosen === ANYWAY) return undefined;
    if (!chosen) return false;
    if (chosen === HOW) {
      await show(guide);
      shown = true;
      text = "CRIX: follow the page beside your code. When it is done:";
      continue;
    }
    if (chosen === DO) await during(waits, doIt());
    if (await there()) { closeGuide(); return true; }
    shown = true;
    text = `Not everything is there yet. ${note}`;
  }
}

// ── Windows: is there a Linux to run in? ──
async function linux() {
  if (await hasLinux()) return true;
  await memory.update(WAITING, true); // it needs a restart
  return await offer({
    note: "CRIX needs WSL: a part of Windows, made by Microsoft, that is not turned on yet. It is free and changes nothing else.",
    guide: setupGuide({ system: "windows", wsl: false }), doIt: installLinux, there: hasLinux,
    waits: "Windows is installing WSL. Restart your computer when it says so, then come back here…",
  }) === true;
}

async function welcomeBack() {
  if (!await hasLinux()) return;
  await memory.update(WAITING, undefined);
  if (await vscode.window.showInformationMessage("WSL is ready, so CRIX can run now.", "Set Up CRIX")) setUp();
}

// ── The program ──
// Gets it, or the newest one. False if there is none after that.
async function getProgram() {
  if (!await linux()) return false;
  if (!comesAlong()) await during("installing in the terminal…", install());
  else if (windows) {
    const why = await during("putting its program into WSL…", unpack(true));
    if (why) return failed(why);
  }
  stop(); // an older one may run
  return !!await doctor("python");
}

// ── Compilers and debuggers ──
async function isReady(language) {
  if (!await linux()) return false;
  if (windows) {
    const why = await during("getting ready…", unpack());
    if (why) return failed(why);
  }
  let found = await doctor(language);
  if (!found) {
    const get = "Install CRIX", settings = "Open Settings";
    const chosen = await vscode.window.showWarningMessage("CRIX needs its program, which is not there yet. It goes into your home folder.", get, settings);
    if (chosen === settings) vscode.commands.executeCommand("workbench.action.openSettings", "crix.");
    if (chosen !== get || !await getProgram()) return false;
    found = await doctor(language);
  }
  if (!found) return failed("its program does not start.");
  if (found.ready) return true;
  output.appendLine(found.text);
  const commands = installCommands(found.text), tools = missingTools(found.text);
  if (!commands.length) return undefined; // crix says what is wrong when it runs
  return offer({
    note: tools.length ? `To run ${NAMES[language]}, CRIX needs ${tools.join(", ")}, not found on your computer.` : "Your system does not let CRIX make its sandbox yet. One setting allows it.",
    guide: setupGuide({ system: windows ? "windows" : process.platform === "darwin" ? "mac" : "linux", wsl: true, language: NAMES[language], tools, commands }),
    doIt: () => inTerminal("CRIX tools", commands), anyway: true,
    there: async () => {
      stop(); // crix looks for tools when it starts
      const now = await doctor(language);
      if (now) output.appendLine(now.text);
      return !!now?.ready;
    },
  });
}

// Whether to run an answer in this language now.
async function prepare(language) {
  if (ready.has(language)) return true;
  if (busy) { vscode.window.showInformationMessage("CRIX is still being set up: see its other message."); return false; }
  busy = true;
  try {
    const is = await isReady(language);
    if (is) ready.add(language);
    return is !== false;
  } finally { busy = false; }
}

// The command: for the language of the open file, or one that is chosen.
async function setUp(open) {
  const language = NAMES[open] ? open : (await vscode.window.showQuickPick(Object.entries(NAMES).map(([id, label]) => ({ label, id })), { title: "CRIX: which language do you write in?" }))?.id;
  if (!language) return;
  ready.delete(language);
  if (await prepare(language) && ready.has(language)) vscode.window.showInformationMessage(`CRIX is ready for ${NAMES[language]}.`);
}

module.exports = { init, prepare, setUp, getProgram, forget: () => ready.clear() };
