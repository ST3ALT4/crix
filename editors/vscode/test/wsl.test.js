// The way to crix on Windows, with a stand-in for wsl.exe that does what it does with --exec.
import { afterAll, expect, mock, test } from "bun:test";
import { chmodSync, mkdtempSync, rmSync, writeFileSync } from "fs";
import { tmpdir } from "os";
import { join } from "path";

const folder = mkdtempSync(join(tmpdir(), "crix-wsl-"));
const settings = { path: "~/my crix", arguments: ["--max-steps=7"], wslDistribution: "Ubuntu" };
mock.module("vscode", () => ({ workspace: { getConfiguration: () => ({ get: (name) => settings[name] }) } }));
Object.defineProperty(process, "platform", { value: "win32" });
afterAll(() => rmSync(folder, { recursive: true }));

const script = (name, text) => {
  writeFileSync(join(folder, name), text);
  chmodSync(join(folder, name), 0o755);
};
script("wsl.exe", `#!/bin/bash\n[ "$1 $2 $3 $4 $5" = "--distribution Ubuntu --cd ~ --exec" ] || exit 9\nshift 5\nexport HOME="${folder}"\necho "a greeting"\nexec "$@"\n`);
script("my crix", `#!/bin/bash\necho "{\\"type\\":\\"args\\",\\"args\\":\\"$*\\"}"\nread -r line\necho "$line"\n`);
process.env.PATH = `${folder}:${process.env.PATH}`;

const { start } = await import("../crix.js");
const talk = () => new Promise((done) => {
  const got = [];
  const crix = start({ log: () => {}, ended: (why, missing) => done({ got, why, missing }), receive: (m) => {
    got.push(m);
    if (m.type === "args") crix.send({ type: "run", code: "$HOME \"'é" });
  } });
});

test("arguments and messages arrive as they are", async () => {
  const { got } = await talk();
  expect(got).toEqual([{ type: "args", args: "--serve --stdio --max-steps=7" }, { type: "run", code: "$HOME \"'é" }]);
});

test("no crix in WSL", async () => {
  settings.path = "no-such-crix";
  expect(await talk()).toMatchObject({ got: [], missing: true, why: 'cannot run "no-such-crix in WSL".' });
});
