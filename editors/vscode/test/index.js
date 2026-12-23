// Runs inside VS Code: see "VS Code" in README.md.
const vscode = require("vscode");
const assert = require("assert");
const path = require("path");

const examples = path.join(__dirname, "..", "..", "..", "examples");
const wait = async (what, test, ms = 15000) => {
  for (const end = Date.now() + ms; Date.now() < end; await new Promise((r) => setTimeout(r, 50))) if (test()) return;
  throw new Error(`timed out: ${what}; ${seen()}`);
};
let seen = () => "";
const open = async (file) => vscode.window.showTextDocument(await vscode.workspace.openTextDocument(path.join(examples, file)), vscode.ViewColumn.One);
const alive = (pid) => { try { process.kill(pid, 0); return true; } catch { return false; } };

exports.run = async () => {
  const { state } = await vscode.extensions.getExtension("crix.crix").activate();
  seen = () => JSON.stringify({ ...state(), last: { ...state().last, steps: undefined, code: undefined } });
  await open("binary_search.c");
  await vscode.commands.executeCommand("crix.run");
  await wait("the first step", () => state().lastStep?.line > 0);
  assert.equal(state().last.function, "search");
  assert.equal(vscode.window.activeTextEditor.document.fileName, path.join(examples, "binary_search.c"), "the code keeps the focus");
  const first = state().lastStep;
  await vscode.commands.executeCommand("crix.next");
  await wait("the next step", () => state().lastStep.step > first.step);
  assert.ok(state().lastStep.text);
  await vscode.commands.executeCommand("crix.previous");
  await wait("the step before", () => state().lastStep.step === first.step);

  const { pid } = state();
  await open("max_depth.py"); // another answer: same tab, same process
  await vscode.commands.executeCommand("crix.run");
  await wait("the second answer", () => state().last.function === "maxDepth" && state().lastStep);
  assert.equal(state().pid, pid);
  if (process.env.CRIX_TEST_HOLD) { // for screenshots
    for (let i = 0; i < 8; ++i) await vscode.commands.executeCommand("crix.next");
    await new Promise((r) => setTimeout(r, +process.env.CRIX_TEST_HOLD));
  }

  const editor = await vscode.window.showTextDocument(await vscode.workspace.openTextDocument({ language: "python", content: "def f(n):\n    return n\n" }), vscode.ViewColumn.One);
  assert.equal(editor.document.languageId, "python");
  await vscode.commands.executeCommand("crix.run");
  await wait("the error", () => state().last.type === "error");
  assert.match(state().last.message, /input:/);

  await vscode.commands.executeCommand("crix.stop");
  await wait("crix to leave", () => !alive(pid));
  assert.deepEqual([state().running, state().open], [false, false]);
  console.log("CRIX extension: all tests passed");
};
