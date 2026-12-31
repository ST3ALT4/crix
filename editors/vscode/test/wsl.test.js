// The way to crix on Windows, with a stand-in for wsl.exe that does what it does with --exec.
import { afterAll, expect, mock, test } from "bun:test";
import { chmodSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "fs";
import { execFileSync } from "child_process";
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

const { hasLinux, start, unpack } = await import("../crix.js");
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

// What the extension for Windows brings, with a small stand-in for the program.
test("the packed program goes into WSL, once", async () => {
  settings.path = "";
  expect(await hasLinux()).toBe(true);
  const program = join(import.meta.dir, "..", "program"), arch = process.arch === "arm64" ? "arm64" : "x64";
  if (existsSync(program)) throw new Error("editors/vscode/program is in the way");
  const version = JSON.parse(readFileSync(join(import.meta.dir, "..", "package.json"), "utf8")).version;
  script("crix", "#!/bin/bash\nexit 127\n"); // hides one that is installed here
  script("wslpath", '#!/bin/bash\necho "$1"\n');
  mkdirSync(join(folder, "pack/crix/bin"), { recursive: true });
  script("pack/crix/bin/crix", `#!/bin/bash\necho run >> "$HOME/runs"\necho "crix ${version}"\n`);
  try {
    mkdirSync(program);
    execFileSync("bash", ["-c", 'tar -czf "$1/$2" -C "$3" crix && cd "$1" && sha256sum "$2" > "$2.sha256"', "-", program, `crix-linux-${arch}.tar.gz`, join(folder, "pack")]);
    const copied = join(import.meta.dir, "..", "install.sh"), had = existsSync(copied);
    if (!had) writeFileSync(copied, readFileSync(join(import.meta.dir, "../../../install.sh")));
    try {
      expect(await unpack()).toBe("");
      const there = join(folder, ".local/share/crix/bin/crix");
      expect(existsSync(there)).toBe(true);
      const { mtimeMs } = await Bun.file(there).stat();
      rmSync(program + `/crix-linux-${arch}.tar.gz.sha256`);
      expect(await unpack()).toBe(""); // as new as the extension: nothing to do
      expect((await Bun.file(there).stat()).mtimeMs).toBe(mtimeMs);
      expect(await unpack(true)).toContain("Error:"); // damaged, and said so
    } finally { if (!had) rmSync(copied); }
  } finally { rmSync(program, { recursive: true, force: true }); }
});
