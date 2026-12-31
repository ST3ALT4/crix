// Runs inside VS Code, from the root of the repository:
//   code --extensionDevelopmentPath=$PWD/editors/vscode --extensionTestsPath=$PWD/editors/vscode/test/index.js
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
  await wait("the second answer", () => state().last?.function === "maxDepth" && state().lastStep);
  assert.equal(state().pid, pid);
  if (process.env.CRIX_TEST_HOLD) { // for screenshots
    for (let i = 0; i < 8; ++i) await vscode.commands.executeCommand("crix.next");
    await new Promise((r) => setTimeout(r, +process.env.CRIX_TEST_HOLD));
  }

  // Hovering, and a line above each example input.
  const { uri } = vscode.window.activeTextEditor.document;
  const lenses = await vscode.commands.executeCommand("vscode.executeCodeLensProvider", uri);
  assert.ok(lenses.some((l) => l.command?.command === "crix.run"));
  const text = vscode.window.activeTextEditor.document.getText();
  const names = new Set(state().last.steps[state().lastStep.step].vars.filter((v) => !v.outer).map((v) => v.name));
  const name = [...names].find((n) => new RegExp(`\\b${n}\\b`).test(text));
  const at = vscode.window.activeTextEditor.document.positionAt(text.search(new RegExp(`\\b${name}\\b`)));
  const hovers = await vscode.commands.executeCommand("vscode.executeHoverProvider", uri, at);
  assert.ok(hovers.some((h) => h.contents.some((c) => c.value?.includes(`${name} = `))), "the value of " + name);

  // An error in the code is underlined, and a change takes that away.
  const editor = await vscode.window.showTextDocument(await vscode.workspace.openTextDocument({ language: "c", content: "// input: n = 1\nint f(int n) {\n    return m;\n}\n" }), vscode.ViewColumn.One);
  const mine = () => vscode.languages.getDiagnostics(editor.document.uri).filter((d) => d.source === "CRIX");
  await vscode.commands.executeCommand("crix.run");
  await wait("the error", () => state().last?.type === "error" && mine().length === 1);
  assert.deepEqual([mine()[0].range.start.line, mine()[0].range.start.character], [2, 11]);
  await editor.edit((e) => e.replace(new vscode.Range(2, 11, 2, 12), "n"));
  await wait("no more error", () => !mine().length);
  await vscode.commands.executeCommand("crix.again");
  await wait("the corrected answer", () => state().last?.answer === "1" && state().lastStep);
  await editor.edit((e) => e.insert(new vscode.Position(1, 0), "\n"));
  assert.match(state().status, /code changed/);

  // The example of the guide: right for its own input, and CRIX finds one on which it is not.
  await vscode.commands.executeCommand("crix.example");
  await vscode.commands.executeCommand("crix.run");
  await wait("the guide's example", () => state().last?.answer === "4" && state().lastStep);

  // A program with a bug, its input and a slow answer beside it.
  await open("programs/max_subarray.cpp");
  await vscode.commands.executeCommand("crix.run");
  await wait("the program", () => state().last?.type === "result" && state().last.stdin?.startsWith("8\n") && state().lastStep, 40000);
  await vscode.commands.executeCommand("crix.check");
  await wait("the failing input", () => state().last?.check?.found && state().lastStep, 60000);
  assert.equal(state().last.check.how, "wrong");
  assert.ok(+state().last.check.expected < 0, "only negative numbers");
  if (process.env.CRIX_TEST_HOLD) await new Promise((r) => setTimeout(r, +process.env.CRIX_TEST_HOLD));

  await vscode.commands.executeCommand("crix.stop");
  await wait("crix to leave", () => !alive(pid));
  assert.deepEqual([state().running, state().open], [false, false]);
  console.log("CRIX extension: all tests passed");
};
