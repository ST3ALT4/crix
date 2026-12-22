#!/usr/bin/env python3
"""
review.py

A hand-checked final test set from the LeetCode test split: the labeller's
labels are pre-filled, a person corrects them in a local web page, and the
result is scored by model/plan/evaluate.py as the "reviewed" test set.

  python3 model/data/review.py pick       # choose the programs (fixed list, written once)
  python3 model/data/review.py page       # write the review page (open it in a browser)
  python3 model/data/review.py save FILE  # FILE: the JSON the page saved -> reviewed_labels/

If review/suggestions.json exists, the page starts from those corrections, gives
their reasons, and leaves only the programs with an open question to do.

The reviewed labels are never used for training, choosing a model or tuning
the labeller. Pre-filled labels can sway a reviewer; report that with scores.
"""

import argparse
import collections
import html
import json
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from labels import DISPLAYS, LAYOUTS, MARKERS, validate  # noqa: E402

TEST = os.path.join(HERE, "leetcode", "data", "arena", "test")
OUT = os.path.join(HERE, "leetcode", "data", "review")
PICKS = os.path.join(HERE, "reviewed_labels", "programs.json")
REVIEWED = os.path.join(HERE, "reviewed_labels")
SUGGESTIONS = os.path.join(OUT, "suggestions.json")   # optional: corrections and questions of a first reviewer
COUNT = 60
MIN_PER_LANG = 6


def language(name: str) -> str:
    return name.rsplit(".", 1)[-1]


def load_test_labels() -> dict:
    d = os.path.join(TEST, "labels")
    out = {}
    for n in sorted(os.listdir(d)):
        if n.endswith(".json"):
            with open(os.path.join(d, n)) as f:
                out[n[:-5]] = json.load(f)
    return out


def pick(labels: dict) -> list:
    """COUNT programs, one per problem, at least MIN_PER_LANG per language, rare layouts first."""
    has = {p: {v["layout"] for v in lab["vars"].values()} for p, lab in labels.items()}
    freq = collections.Counter(l for s in has.values() for l in s)
    rarity = {p: sum(1 / freq[l] for l in s if l != "SCALAR") for p, s in has.items()}
    rng = random.Random(0)
    order = sorted(labels, key=lambda p: (-rarity[p], rng.random()))
    chosen, problems = [], set()

    def take(p):
        prob = labels[p].get("problem", p)
        if prob in problems or p in chosen or not labels[p]["vars"]:
            return False
        chosen.append(p)
        problems.add(prob)
        return True

    for lang in sorted({language(p) for p in labels}):
        n = 0
        for p in order:
            if n == MIN_PER_LANG:
                break
            if language(p) == lang and take(p):
                n += 1
    for p in order:
        if len(chosen) == COUNT:
            break
        take(p)
    return sorted(chosen)


def page(names: list, labels: dict, path: str) -> None:
    items, suggested = [], {}
    if os.path.exists(SUGGESTIONS):
        with open(SUGGESTIONS) as f:
            suggested = json.load(f)
    for n in names:
        lab = labels[n]
        with open(lab["source"]) as f:
            src = f.read()
        items.append({"name": n, "source": src, "vars": lab["vars"], "primary": lab.get("primary", {}),
                      "title": lab.get("title", ""), "problem": lab.get("problem", ""),
                      "fix": suggested.get(n)})
    data = json.dumps({"items": items, "layouts": LAYOUTS, "displays": DISPLAYS, "markers": list(MARKERS)})
    with open(path, "w") as f:
        f.write(PAGE.replace("__DATA__", data.replace("</", "<\\/")))


def save(path: str) -> None:
    with open(path) as f:
        got = json.load(f)
    os.makedirs(REVIEWED, exist_ok=True)
    labels = load_test_labels()
    written, bad = 0, 0
    for name, r in got.get("programs", {}).items():
        if not r.get("done"):
            continue
        lab = {"source": labels[name]["source"], "problem": labels[name].get("problem"), "vars": {}, "primary": {}}
        for k, v in r["vars"].items():
            out = {"layout": v["layout"], "display": v["display"]}
            if v["display"] in MARKERS and v.get("target"):
                out["target"] = v["target"]
            lab["vars"][k] = out
        lab["primary"] = {fn: names for fn, names in r.get("primary", {}).items() if names}
        errs = validate(lab)
        if errs:
            bad += 1
            print(f"  {name}: {'; '.join(errs)}", file=sys.stderr)
            continue
        with open(os.path.join(REVIEWED, name + ".json"), "w") as f:
            json.dump(lab, f, indent=1)
        written += 1
    print(f"wrote {written} reviewed label files to {REVIEWED}" + (f", {bad} rejected" if bad else ""))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["pick", "page", "save"])
    ap.add_argument("file", nargs="?")
    args = ap.parse_args()
    if args.cmd == "save":
        save(args.file)
        return
    labels = load_test_labels()
    if args.cmd == "pick":
        if os.path.exists(PICKS):
            sys.exit(f"{PICKS} exists: the set is fixed once chosen")
        names = pick(labels)
        os.makedirs(REVIEWED, exist_ok=True)
        with open(PICKS, "w") as f:
            json.dump(names, f, indent=1)
        langs = collections.Counter(language(n) for n in names)
        lays = collections.Counter(l for n in names for l in {v["layout"] for v in labels[n]["vars"].values()})
        nvars = sum(len(labels[n]["vars"]) for n in names)
        print(f"{len(names)} programs, {nvars} variables -> {PICKS}\n  languages {dict(langs)}\n"
              f"  programs with each layout {dict(lays)}")
        return
    with open(PICKS) as f:
        names = json.load(f)
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, "review.html")
    page(names, labels, path)
    print(f"open {path}")


PAGE = r"""<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><title>CRIX label review</title>
<style>
:root { color-scheme: light dark; --bg:#fbfbfa; --fg:#1d1d1b; --mute:#6b6a66; --line:#e3e2de; --acc:#2f6fb0;
        --warn:#b3541e; --ok:#2e7d4f; --code:#f3f2ef; }
@media (prefers-color-scheme: dark) { :root { --bg:#1b1b1a; --fg:#e8e7e3; --mute:#9a9893; --line:#33322f;
        --acc:#7fb0e6; --warn:#e3925f; --ok:#73c193; --code:#242422; } }
* { box-sizing: border-box; }
body { margin:0; font:14px/1.45 system-ui, sans-serif; background:var(--bg); color:var(--fg);
       display:grid; grid-template-columns: 230px 1fr; height:100vh; }
nav { border-right:1px solid var(--line); overflow:auto; padding:12px 8px; }
nav h1 { font-size:14px; margin:0 6px 4px; }
nav .sum { color:var(--mute); margin:0 6px 10px; font-size:12px; }
nav button { display:flex; justify-content:space-between; width:100%; text-align:left; border:0; background:none;
             color:inherit; padding:5px 6px; border-radius:6px; cursor:pointer; font:inherit; font-size:13px; }
nav button.cur { background:var(--code); }
nav button .st { color:var(--mute); } nav button .st.done { color:var(--ok); }
main { display:grid; grid-template-columns: minmax(0,1fr) minmax(0,1fr); overflow:hidden; }
pre { margin:0; overflow:auto; padding:12px 14px; background:var(--code); font:12.5px/1.5 ui-monospace, monospace; }
pre .ln { color:var(--mute); user-select:none; display:inline-block; width:3ch; text-align:right; margin-right:12px; }
pre .hl { background: color-mix(in srgb, var(--acc) 22%, transparent); }
section { overflow:auto; padding:12px 16px 40px; }
h2 { font-size:15px; margin:0 0 2px; } .meta { color:var(--mute); margin-bottom:12px; font-size:12px; }
h3 { font-size:13px; margin:16px 0 6px; }
table { border-collapse:collapse; width:100%; font-size:13px; }
th, td { text-align:left; padding:4px 6px; border-bottom:1px solid var(--line); vertical-align:middle; }
th { color:var(--mute); font-weight:500; font-size:12px; }
td.name { font-family:ui-monospace, monospace; cursor:pointer; }
tr.unc td.name::after { content:" uncertain"; color:var(--warn); font:11px system-ui; }
tr.changed td { background: color-mix(in srgb, var(--acc) 10%, transparent); }
tr.why td { color:var(--mute); font-size:12px; padding-top:0; }
ul.ask { margin:0 0 12px; padding:8px 12px 8px 28px; border-left:3px solid var(--warn); background:var(--code); }
select { font:inherit; font-size:12.5px; background:var(--bg); color:inherit; border:1px solid var(--line);
         border-radius:5px; padding:2px 4px; max-width:150px; }
.bar { display:flex; gap:8px; align-items:center; margin:18px 0 0; flex-wrap:wrap; }
.bar button { font:inherit; padding:6px 12px; border-radius:6px; border:1px solid var(--line); background:var(--bg);
              color:inherit; cursor:pointer; }
.bar button.primary { background:var(--acc); border-color:var(--acc); color:#fff; }
.hint { color:var(--mute); font-size:12px; }
label.pri { margin-right:10px; font-family:ui-monospace, monospace; font-size:12.5px; }
</style></head><body>
<nav><h1>Label review</h1><div class="sum" id="sum"></div><div id="list"></div>
<div class="bar"><button class="primary" id="save">Save JSON</button></div>
<p class="hint" style="margin:8px 6px">Progress is kept in this browser. Save, then run
<code>review.py save FILE</code>.</p></nav>
<main><pre id="code"></pre><section id="form"></section></main>
<script>
const D = __DATA__;
const KEY = "crix-review-v4";
const state = JSON.parse(localStorage.getItem(KEY) || "{}");
let cur = 0;
const esc = s => s.replace(/[&<>]/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;"}[c]));
function rec(it) {
  if (!state[it.name]) {
    const vars = {};
    for (const [k, v] of Object.entries(it.vars))
      vars[k] = {layout: v.layout, display: v.display, target: v.target || ""};
    const primary = {};
    for (const [fn, names] of Object.entries(it.primary)) primary[fn] = [...names];
    const f = it.fix;
    if (f) {
      for (const [k, v] of Object.entries(f.vars)) vars[k] = {layout: v.layout, display: v.display, target: v.target || ""};
      Object.assign(primary, structuredClone(f.primary));
    }
    state[it.name] = {vars, primary, done: !!f && !f.questions.length};   // only open questions wait for a person
  }
  return state[it.name];
}
function store() { localStorage.setItem(KEY, JSON.stringify(state)); list(); }
function list() {
  const done = D.items.filter(it => state[it.name] && state[it.name].done).length;
  document.getElementById("sum").textContent = `${done} of ${D.items.length} programs done`;
  const el = document.getElementById("list");
  el.innerHTML = "";
  D.items.forEach((it, i) => {
    const b = document.createElement("button");
    const d = state[it.name] && state[it.name].done;
    b.className = i === cur ? "cur" : "";
    b.innerHTML = `<span>${esc(it.name)}</span><span class="st ${d ? "done" : ""}">${d ? "done" : it.fix && it.fix.questions.length ? "question" : ""}</span>`;
    b.onclick = () => { cur = i; show(); };
    el.appendChild(b);
  });
}
function code(it, word) {
  const re = word ? new RegExp(`\\b${word.replace(/[^\w]/g, "")}\\b`) : null;
  document.getElementById("code").innerHTML = it.source.split("\n").map((l, i) =>
    `<span class="${re && re.test(l) ? "hl" : ""}"><span class="ln">${i + 1}</span>${esc(l)}</span>`).join("\n");
}
function opts(list, v) { return list.map(x => `<option ${x === v ? "selected" : ""}>${x}</option>`).join(""); }
function show() {
  const it = D.items[cur], r = rec(it);
  code(it);
  const fns = {};
  for (const k of Object.keys(r.vars)) {
    const [fn, name] = k.includes("::") ? k.split("::") : ["", k];
    (fns[fn] = fns[fn] || []).push([k, name]);
  }
  const keys = Object.keys(r.vars).sort((a, b) =>
    (!!it.vars[b].uncertain - !!it.vars[a].uncertain) || a.localeCompare(b));
  let h = `<h2>${esc(it.title || it.name)}</h2><div class="meta">${esc(it.name)} · problem ${esc(String(it.problem))}
    · click a variable name to highlight it in the code</div>`;
  if (it.fix && it.fix.questions.length)
    h += `<ul class="ask">${it.fix.questions.map(q => `<li>${esc(q)}</li>`).join("")}</ul>`;
  for (const [fn, vs] of Object.entries(fns)) {
    const names = vs.map(v => v[1]);
    h += `<h3>${esc(fn || "(any function)")}</h3><table><tr><th>variable</th><th>layout</th><th>display</th><th>target</th></tr>`;
    for (const k of keys.filter(k => vs.some(v => v[0] === k))) {
      const v = r.vars[k], g = it.vars[k], name = k.split("::").pop();
      const changed = v.layout !== g.layout || v.display !== g.display || (v.target || "") !== (g.target || "");
      const marker = D.markers.includes(v.display);
      h += `<tr class="${g.uncertain ? "unc" : ""} ${changed ? "changed" : ""}" data-k="${esc(k)}">
        <td class="name" data-w="${esc(name)}">${esc(name)}</td>
        <td><select data-f="layout">${opts(D.layouts, v.layout)}</select></td>
        <td><select data-f="display">${opts(D.displays, v.display)}</select></td>
        <td>${marker ? `<select data-f="target"><option value="">(unknown)</option>${opts(names.filter(n => n !== name), v.target)}</select>` : ""}</td></tr>`;
      const s = it.fix && it.fix.vars[k];
      if (s) h += `<tr class="why"><td colspan="4">was ${esc(g.layout)} / ${esc(g.display)}${g.target ? " → " + esc(g.target) : ""}: ${esc(s.why)}</td></tr>`;
    }
    h += `</table><div style="margin-top:6px"><span class="hint">main structure:</span> ` +
      names.filter(n => r.vars[`${fn}::${n}`] && r.vars[`${fn}::${n}`].layout !== "SCALAR").map(n =>
        `<label class="pri"><input type="checkbox" data-fn="${esc(fn)}" value="${esc(n)}"
          ${(r.primary[fn] || []).includes(n) ? "checked" : ""}> ${esc(n)}</label>`).join("") + `</div>`;
  }
  h += `<div class="bar"><button id="prev">Previous</button>
    <button class="primary" id="done">${r.done ? "Done ✓ (next)" : "Mark done and next"}</button>
    <button id="reset">Reset this program</button></div>`;
  const form = document.getElementById("form");
  form.innerHTML = h;
  form.querySelectorAll("select").forEach(s => s.onchange = () => {
    const k = s.closest("tr").dataset.k;
    r.vars[k][s.dataset.f] = s.value;
    if (s.dataset.f === "display" && !D.markers.includes(s.value)) r.vars[k].target = "";
    store(); show();
  });
  form.querySelectorAll("td.name").forEach(td => td.onclick = () => code(it, td.dataset.w));
  form.querySelectorAll("input[type=checkbox]").forEach(c => c.onchange = () => {
    const fn = c.dataset.fn, s = new Set(r.primary[fn] || []);
    c.checked ? s.add(c.value) : s.delete(c.value);
    r.primary[fn] = [...s];
    store();
  });
  document.getElementById("prev").onclick = () => { cur = Math.max(0, cur - 1); show(); };
  document.getElementById("done").onclick = () => { r.done = true; store(); cur = Math.min(D.items.length - 1, cur + 1); show(); };
  document.getElementById("reset").onclick = () => { delete state[it.name]; store(); show(); };
  list();
}
D.items.forEach(rec);
cur = Math.max(0, D.items.findIndex(it => !state[it.name].done));
document.getElementById("save").onclick = () => {
  const blob = new Blob([JSON.stringify({programs: state}, null, 1)], {type: "application/json"});
  const a = document.createElement("a");
  a.href = URL.createObjectURL(blob);
  a.download = "crix_review.json";
  a.click();
};
show();
</script></body></html>
"""


if __name__ == "__main__":
    main()
