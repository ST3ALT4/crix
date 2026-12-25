<script lang="ts">
  // The box the reader writes an answer in: CodeMirror in the page's colours.
  import { defaultKeymap, history, historyKeymap, indentWithTab } from "@codemirror/commands";
  import { cppLanguage } from "@codemirror/lang-cpp";
  import { goLanguage } from "@codemirror/lang-go";
  import { pythonLanguage } from "@codemirror/lang-python";
  import { rustLanguage } from "@codemirror/lang-rust";
  import { bracketMatching, HighlightStyle, indentOnInput, indentUnit, syntaxHighlighting } from "@codemirror/language";
  import { Compartment, EditorState, type Extension } from "@codemirror/state";
  import { drawSelection, EditorView, highlightActiveLine, highlightActiveLineGutter, highlightSpecialChars, keymap, lineNumbers, placeholder } from "@codemirror/view";
  import { tags as t } from "@lezer/highlight";
  import { onMount } from "svelte";

  let { code, language, onchange, onrun }: {
    code: string;
    language: string;
    onchange: (code: string, replaced: boolean) => void; // replaced: nothing of the old code is left
    onrun: () => void;
  } = $props();

  let box: HTMLElement;
  let view = $state.raw<EditorView>();
  export const focus = () => view?.focus();

  const modes: Record<string, Extension> = { c: cppLanguage, cpp: cppLanguage, python: pythonLanguage, rust: rustLanguage, go: goLanguage };
  const mode = new Compartment();
  const modeOf = (l: string) => [modes[l] ?? [], indentUnit.of(l === "go" ? "\t" : "    ")];

  const colours = HighlightStyle.define([
    { tag: [t.keyword, t.modifier, t.operatorKeyword, t.self], color: "var(--accent)" },
    { tag: [t.string, t.character], color: "var(--done)" },
    { tag: [t.number, t.bool, t.null], color: "var(--changed)" },
    { tag: [t.typeName, t.className, t.namespace], color: "var(--compare)" },
    { tag: [t.function(t.definition(t.variableName)), t.function(t.definition(t.name))], fontWeight: "600" },
    { tag: [t.comment, t.meta], color: "var(--dim)" },
  ]);
  const look = EditorView.theme({
    "&": { height: "100%", backgroundColor: "var(--panel)", color: "var(--text)", fontSize: "14px" },
    "&.cm-focused": { outline: "2px solid var(--accent)", outlineOffset: "-2px" },
    ".cm-scroller": { fontFamily: "var(--mono)", lineHeight: "1.6" },
    ".cm-content": { caretColor: "var(--text)", padding: "10px 0" },
    ".cm-cursor": { borderLeftColor: "var(--text)" },
    ".cm-gutters": { backgroundColor: "var(--panel)", color: "var(--dim)", border: "0" },
    ".cm-lineNumbers .cm-gutterElement": { minWidth: "40px", paddingRight: "12px" },
    ".cm-activeLine, .cm-activeLineGutter": { backgroundColor: "color-mix(in srgb, var(--window) 45%, transparent)" },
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
          EditorState.tabSize.of(4), mode.of(modeOf(language)),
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
</script>

<div class="box" bind:this={box}></div>

<style>
  .box { height: 100%; min-height: 0; overflow: hidden; }
</style>
