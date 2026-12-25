// Builds src/ into dist/index.html: one file with the script and styles in it,
// so the page needs nothing else, online or on disk.
import { compile, compileModule } from "svelte/compiler";
import type { BunPlugin } from "bun";

const ts = new Bun.Transpiler({ loader: "ts" });

const svelte: BunPlugin = {
  name: "svelte",
  setup(build) {
    build.onLoad({ filter: /\.svelte$/ }, async ({ path }) => {
      const out = compile(await Bun.file(path).text(), { filename: path, generate: "client", css: "injected" });
      for (const w of out.warnings) console.warn(`${path}: ${w.message}`);
      return { contents: out.js.code, loader: "js" };
    });
    build.onLoad({ filter: /\.svelte\.ts$/ }, async ({ path }) => {
      const js = ts.transformSync(await Bun.file(path).text());
      return { contents: compileModule(js, { filename: path, generate: "client" }).js.code, loader: "js" };
    });
  },
};

const root = import.meta.dir;
const built = await Bun.build({
  entrypoints: [`${root}/src/main.ts`],
  target: "browser",
  conditions: ["browser", "svelte"],
  define: { "process.env.NODE_ENV": '"production"' },
  minify: true,
  plugins: [svelte],
});
if (!built.success) {
  for (const log of built.logs) console.error(log);
  process.exit(1);
}
const script = (await built.outputs[0].text()).replaceAll("</script", "<\\/script");
const html = await Bun.file(`${root}/src/index.html`).text();
// A function, so that "$&" and the like in the script stay as they are.
const face = async (file: string, more: string) =>
  `@font-face { font-family: "Host Grotesk"; font-weight: 300 800; ${more} src: url(data:font/woff2;base64,${Buffer.from(await Bun.file(`${root}/src/fonts/${file}`).arrayBuffer()).toString("base64")}); }`;
const fonts = [
  "/* Host Grotesk, SIL Open Font License 1.1: ui/src/fonts/FONT-LICENSE */",
  await face("font-ext.woff2", "unicode-range: U+0100-02BA, U+20A0-20C0;"),
  await face("font.woff2", ""),
].join("\n  ");
const page = html.replace("/* font */", () => fonts).replace("<!-- script -->", () => `<script type="module">${script}</script>`);
await Bun.write(`${root}/dist/index.html`, page);
console.log(`ui/dist/index.html: ${(page.length / 1024).toFixed(0)} KB`);
