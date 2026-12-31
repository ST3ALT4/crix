<script lang="ts">
  // The box the reader writes an answer in: CodeMirror in the page's colours.
  import { defaultKeymap, history, historyKeymap, indentWithTab } from "@codemirror/commands";
  import { cppLanguage } from "@codemirror/lang-cpp";
  import { goLanguage } from "@codemirror/lang-go";
  import { pythonLanguage } from "@codemirror/lang-python";
  import { rustLanguage } from "@codemirror/lang-rust";
  import { bracketMatching, HighlightStyle, indentOnInput, indentUnit, syntaxHighlighting } from "@codemirror/language";
  import { Compartment, EditorState, StateEffect, StateField, type Extension } from "@codemirror/state";
  import { Decoration, type DecorationSet, drawSelection, EditorView, highlightActiveLine, highlightActiveLineGutter, highlightSpecialChars, keymap, lineNumbers, placeholder } from "@codemirror/view";
  import { tags as t } from "@lezer/highlight";
  import { onMount } from "svelte";

  let { code, language, line = 0, marks = [], onchange, onrun }: {
    code: string;
    language: string;
    line?: number; // the one that runs now, from 1
    marks?: number[]; // those a wrong output comes from
    onchange: (code: string, replaced: boolean) => void; // replaced: nothing of the old code is left
    onrun: () => void;
  } = $props();

  let box: HTMLElement;
  let view = $state.raw<EditorView>();
  export const focus = () => view?.focus();

  const modes: Record<string, Extension> = { c: cppLanguage, cpp: cppLanguage, python: pythonLanguage, rust: rustLanguage, go: goLanguage };
  const mode = new Compartment();
  const modeOf = (l: string) => [modes[l] ?? [], indentUnit.of(l === "go" ? "\t" : "    ")];

  // The line that runs. It stays on its text while that is edited.
  const setNow = StateEffect.define<{ line: number; marks: number[] }>();
  const nowLine = StateField.define<DecorationSet>({
    create: () => Decoration.none,
    update: (marks, tr) => {
      for (const e of tr.effects) if (e.is(setNow))
        return Decoration.set([...new Set([...e.value.marks, e.value.line])].filter((n) => n > 0 && n <= tr.state.doc.lines).sort((a, b) => a - b).map((n) =>
          Decoration.line({ class: [e.value.marks.includes(n) && "cm-cause", n === e.value.line && "cm-now"].filter(Boolean).join(" ") }).range(tr.state.doc.line(n).from)));
      return marks.map(tr.changes);
    },
    provide: (f) => EditorView.decorations.from(f),
  });

  const colours = HighlightStyle.define([
    { tag: [t.keyword, t.modifier, t.operatorKeyword, t.self, t.typeName, t.className, t.namespace], fontWeight: "600" },
    { tag: [t.comment, t.meta], color: "var(--dim)" },
  ]);
  const look = EditorView.theme({
    "&": { height: "100%", backgroundColor: "var(--panel)", color: "var(--text)", fontSize: "14px" },
    "&.cm-focused": { outline: "none" },
    ".cm-scroller": { fontFamily: "var(--mono)", lineHeight: "1.6" },
    ".cm-content": { caretColor: "var(--text)", padding: "10px 0" },
    ".cm-cursor": { borderLeftColor: "var(--text)" },
    ".cm-gutters": { backgroundColor: "var(--panel)", color: "var(--dim)", border: "0" },
    ".cm-lineNumbers .cm-gutterElement": { minWidth: "40px", paddingRight: "12px" },
    ".cm-activeLine, .cm-activeLineGutter": { backgroundColor: "transparent" },
    "&.cm-focused .cm-activeLineGutter": { color: "var(--text)" },
    ".cm-line.cm-cause": { boxShadow: "inset 2px 0 var(--error)" },
    ".cm-line.cm-now": { backgroundColor: "var(--window)", boxShadow: "inset 2px 0 var(--text)" },
    "&.cm-focused > .cm-scroller > .cm-selectionLayer .cm-selectionBackground, .cm-selectionBackground": { background: "color-mix(in srgb, var(--accent) 30%, transparent)" },
    "&.cm-focused .cm-matchingBracket": { backgroundColor: "var(--window)", outline: "1px solid var(--accent)" },
    "&.cm-focused .cm-nonmatchingBracket": { backgroundColor: "transparent", outline: "1px solid var(--error)" },
    ".cm-placeholder": { color: "var(--dim)" },
  });

  onMount(() => {
    const made = new EditorView({
      parent: box,
      state: EditorState.create({
        doc: code,
        extensions: [
          // Before the default keys, where Ctrl+Enter adds a line.
          keymap.of([{ key: "Mod-Enter", run: () => (onrun(), true) }]),
          lineNumbers(), highlightActiveLine(), highlightActiveLineGutter(), highlightSpecialChars(), drawSelection(),
          history(), indentOnInput(), bracketMatching(), syntaxHighlighting(colours), look,
          EditorState.tabSize.of(4), mode.of(modeOf(language)), nowLine,
          placeholder("Paste or type your answer here"),
          // Escape, then Tab, leaves the box: CodeMirror does that itself.
          keymap.of([...defaultKeymap, ...historyKeymap, indentWithTab]),
          EditorView.contentAttributes.of({ "aria-label": "Your code", "aria-describedby": "code-keys" }),
          EditorView.updateListener.of((u) => {
            if (!u.docChanged) return;
            const now = u.state.doc.toString();
            if (now === code) return; // it came from outside
            let replaced = false;
            u.changes.iterChanges((from, to) => { if (from === 0 && to === u.startState.doc.length) replaced = true; });
            onchange(now, replaced);
          }),
        ],
      }),
    });
    view = made;
    return () => made.destroy();
  });
  $effect(() => {
    if (view && view.state.doc.toString() !== code) view.dispatch({ changes: { from: 0, to: view.state.doc.length, insert: code } });
  });
  $effect(() => {
    view?.dispatch({ effects: mode.reconfigure(modeOf(language)) });
  });
  $effect(() => {
    if (!view) return;
    view.dispatch({ effects: setNow.of({ line, marks }) });
    if (!line || line > view.state.doc.lines) return;
    // Scrolls the box only, not the page around it.
    const at = view.lineBlockAt(view.state.doc.line(line).from), box = view.scrollDOM;
    if (at.top < box.scrollTop + 40) box.scrollTop = at.top - 80;
    else if (at.bottom > box.scrollTop + box.clientHeight - 40) box.scrollTop = at.bottom - box.clientHeight + 80;
  });
</script>

<div class="box" bind:this={box}></div>

<style>
  .box { height: 100%; min-height: 0; overflow: hidden; }
</style>
