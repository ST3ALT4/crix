<script lang="ts">
  import CodeBox from "./CodeBox.svelte";
  import Finding from "./Finding.svelte";
  import { origin } from "./origin";
  import SceneView from "./SceneView.svelte";
  import TestCase from "./TestCase.svelte";
  import { argsOf, draftOf, EXAMPLE, exampleOf, formOf, onlyNamed, readableInput, runMessage, sameCase, sameCode, type Draft } from "./draft";
  import { canEdit, elementName, literal, withEdit, withoutEdit } from "./edit";
  import { walks, withGraphs } from "./graph";
  import { extentOf, FLAT, inUse, kindOf, oneLine, type Extent } from "./layout";
  import { connect, type Link } from "./link";
  import { groupOf, groups as groupsOf, LINKED } from "./linked";
  import { guessLanguage, LANGUAGES } from "./language";
  import { clampStep, stepDuration } from "./playback";
  import { STAGES, type Answer, type Edit, type Message, type Result, type Scene, type Value } from "./protocol";
  import { stops as stopsOf, tell as tellStory, withMembers } from "./story";

  let received = $state.raw<Result | null>(null);
  // Structures the reader wants as a table, not as a graph.
  let tables = $state.raw(new Set<string>());
  const walked = $derived(received ? walks(received) : new Map());
  const result = $derived(received && withGraphs(received, walked, tables));
  let at = $state(0);
  let playing = $state(false);
  let speed = $state(1);
  let status = $state("Connecting…");
  let running = $state(false);
  let error = $state("");
  let connected = $state(false);
  let current = $state<number | undefined>(); // the code CRIX has now
  let editor = $state(true);
  let everyLine = $state(false);
  // The value being changed, and with an editor the example input.
  let editing = $state<{ name: string; old: string; typed: string; error: string } | null>(null);
  let inputTyped = $state<string | null>(null);
  let returnTo = -1; // the step to show when the changed run is back
  // Without an editor the code is written here, beside the steps. What CRIX sends
  // fills the draft until the reader changes it; from then on it is theirs.
  let draft = $state.raw<Draft>({ language: "python", code: "", input: "" });
  let mine = false;
  let sent: Draft | undefined; // the draft that was run last
  let known: "" | "crix" | "reader" = ""; // who chose the language; "" = guessed
  let greeted = false;
  let problem = $state(""); // why the draft was not run
  let writer = $state<{ focus: () => void }>();
  let pastBox = $state<HTMLElement>();
  let pastOpen = $state(false);
  let enlarged = $state.raw(new Set<string>()); // structures the reader wants drawn
  // A slow answer that is surely right, to compare with.
  let reference = $state("");
  let anyOrder = $state(false);
  let example = $state.raw<Draft>(); // the draft that was checked
  let split = $state(46); // width of the code, in %
  let both = $state<HTMLElement>();

  const form = $derived(formOf(draft));
  const steps = $derived(result?.steps ?? []);
  const step = $derived(steps[at]);
  // The editor sent other code since: this result can be looked at, not changed.
  const outdated = $derived(!!received && received.run !== current);
  // The code or the test case here is not the one that ran.
  const otherCode = $derived(!editor && !!received && !sameCode(draft, received));
  const otherCase = $derived(!editor && !!received && !otherCode && !sameCase(draft, received));
  const locked = $derived(running || outdated || otherCode || otherCase);
  const story = $derived(result ? tellStory(result) : []);
  const causes = $derived(result ? origin(result) : []); // of a wrong output
  const now = $derived(story[at]);
  const stops = $derived(stopsOf(story, everyLine));
  const pos = $derived(Math.max(0, stops.findLastIndex((i) => i <= at)));
  const groups = $derived(groupsOf(steps));
  // Scenes that share nodes are drawn together.
  const drawings = $derived.by(() => {
    const out = new Map<string, Scene[]>();
    for (const s of step?.scenes ?? []) {
      const key = LINKED.includes(s.layout) ? groupOf(groups, s) : s.title;
      const list = out.get(key);
      if (list) list.push(s);
      else out.set(key, [s]);
    }
    // A graph comes before the table of edges it was built from.
    return [...out].sort(([, a], [, b]) => +(b[0].layout === "GRAPH") - +(a[0].layout === "GRAPH"));
  });
  const large = $derived(inUse(drawings.map(([, [s]]) => s), stops.map((i) => codeLines[story[i].line - 1] ?? ""), pos));
  const drawn = $derived(drawings.filter(([, [s]]) => large.has(s.title) || enlarged.has(s.title) || !FLAT.includes(s.layout)));
  const small = $derived(drawings.filter((d) => !drawn.includes(d)).map(([, [s]]) => s));
  function enlarge(name: string, on: boolean) {
    const e = new Set(enlarged);
    if (on) e.add(name); else e.delete(name);
    enlarged = e;
  }
  const readable = (value: string) => value.replace(/\b0x0+\b|\bNone\b/g, "null");
  // Plain values the picture does not show already.
  const early = $derived(["c", "cpp", "rust"].includes(result?.language ?? ""));
  const vars = $derived.by(() => {
    const drawn = new Set((step?.scenes ?? []).flatMap((s) => [s.title, ...(s.nodes ?? []).flatMap((n) => n.pointers ?? [])]));
    return withMembers(step?.vars ?? []).filter((v) => !v.outer && !drawn.has(v.name) && v.name !== "_"
      && (!early || v.member || now?.known.has(v.name)) && !/^([{<]|\[\[|0x0*[1-9a-f])/.test(v.value));
  });
  const calls = $derived(now?.calls ?? []);
  // In another call the same names hold other values: that is not a change.
  const sameCall = $derived(calls.length === (story[at - 1]?.calls.length ?? -1) && calls.at(-1)?.label === story[at - 1]?.calls.at(-1)?.label);
  const codeLines = $derived(result?.code.replace(/\n$/, "").split("\n") ?? []);
  const output = $derived(steps.slice(0, at + 1).map((s) => s.stdout ?? "").join(""));
  // One cell size per variable for the whole run.
  const extents = $derived.by(() => {
    const byName = new Map<string, Result["steps"][0]["scenes"]>();
    for (const s of steps) for (const scene of s.scenes) {
      const list = byName.get(scene.title);
      if (list) list.push(scene);
      else byName.set(scene.title, [scene]);
    }
    return new Map([...byName].map(([name, scenes]): [string, Extent] => [name, extentOf(scenes)]));
  });

  function receive(m: Message) {
    if (m.type === "stage" || m.type === "error" || m.type === "result") current = m.run;
    if (m.type === "hello") {
      editor = m.editor;
      if (!m.editor && m.answer) take(m.answer);
      if (greeted) return; // the connection is back: the reader stays where they are
      greeted = true;
      status = m.editor ? "Waiting for the editor…" : m.answer ? "Starting…" : "";
      if (!m.editor && !m.answer) requestAnimationFrame(() => writer?.focus());
    } else if (m.type === "stage") {
      running = true;
      playing = false;
      error = "";
      status = STAGES[m.stage] ?? m.stage;
    } else if (m.type === "error") {
      running = false;
      error = m.message;
      returnTo = -1;
    } else if (m.type === "step") {
      at = clampStep(m.step, steps.length);
      if (!story[at]?.key) everyLine = true;
    } else if (m.type === "move") {
      go(pos + m.by);
    } else if (m.type === "result") {
      // The same result again, after the connection was lost: keep the place and what is being typed.
      if (received && !running && m.run === received.run && m.input === received.input && m.stdin === received.stdin && !m.check === !received.check && JSON.stringify(m.edits) === JSON.stringify(received.edits)) return;
      if (!editor) {
        if (m.check?.found && sent === draft) mine = false; // the failing input takes the place of the example
        take(m);
        // The keys are the steps' now, unless the reader is already writing the next one.
        if (running && draft === sent) (document.activeElement as HTMLElement | null)?.blur();
      }
      running = false;
      error = "";
      received = m;
      editing = null;
      if (inputTyped !== null) inputTyped = exampleOf(m);
      if (m.check?.found && !stopsOf(story, everyLine).includes(m.check.step ?? 0)) everyLine = true;
      at = clampStep(Math.max(0, m.check?.step ?? returnTo), m.steps.length);
      returnTo = -1;
      if (!m.steps.length) error = "The answer ran, but no step of it was recorded.";
      else tell();
    }
  }

  let link: Link | undefined;
  const post = async (m: object) => link?.send(m);
  $effect(() => {
    link = connect(receive, (yes) => (connected = yes));
    return () => link?.close();
  });

  // Tells the editor where we are: one message at a time, always ending on the latest step.
  let told = -1;
  let telling = false;
  async function tell() {
    if (telling) return;
    telling = true;
    told = -1;
    while (told !== at) {
      told = at;
      if (!outdated) await post({ type: "step", run: received?.run, step: at, line: now?.line ?? 0, text: now?.text ?? "" });
    }
    telling = false;
  }

  // ── Writing code ──
  function take(a: Answer) {
    if (mine) return;
    draft = draftOf(a);
    known = "crix";
  }
  function write(change: Partial<Draft>) {
    problem = "";
    mine = true;
    draft = { ...draft, ...change };
  }
  function writeCode(code: string, replaced: boolean) {
    if (known === "crix" && replaced) known = ""; // other code
    const next = { ...draft, code, language: (!known && guessLanguage(code)) || draft.language };
    write(replaced ? onlyNamed({ ...next, fn: undefined }) : next);
  }
  // Starts what `message` asks for; the step `back` is shown once it is there. Returns why it was refused, "" if it was not.
  async function begin(message: object, note = "Starting…", back = -1): Promise<string> {
    returnTo = back;
    playing = false;
    editing = null;
    running = true;
    status = note;
    const refused = await post(message) ?? "";
    if (refused) {
      running = false;
      returnTo = -1;
    }
    return refused;
  }
  async function runDraft(check = false) {
    const run = runMessage(draft);
    problem = "problem" in run ? run.problem : "";
    if (!("message" in run)) return;
    const compare = reference.trim() ? { reference: { language: guessLanguage(reference) || draft.language, code: reference }, any_order: anyOrder } : {};
    const message = check ? { ...run.message, ...compare, type: "check" } : run.message;
    sent = draft;
    if (check) example = draft;
    error = "";
    problem = await begin(message);
  }

  // Why does it fail? With an editor, of the code CRIX has.
  async function checkRun(again: { strict?: true; any_order?: true } = {}) {
    if (locked) return;
    const refused = await begin({ type: "check", run: received?.run, strict: false, ...again });
    if (refused) error = refused;
  }

  // ── Changing values ──
  function edit(name: string, old: string) {
    playing = false;
    editing = { name, old, typed: old.replace(/^(['"])(.*)\1$/s, "$2"), error: "" };
  }
  const editElement = (scene: Scene, index: number | string, value: string) => {
    if (locked || !result || !step || !calls.length || (early && !now?.known.has(scene.title))) return null;
    const name = elementName(scene, step, result.language, index, value);
    // The cells of a text are bare characters.
    const bare = /string|char/.test(scene.type) && !/^'/.test(value) && !/vector|Vec|list/.test(scene.type);
    return name && (() => edit(name, bare ? `'${value}'` : value));
  };
  async function rerun(input: string, edits: { step: number; name: string; value: string }[], step: number) {
    if (locked) return;
    const refused = await begin({ type: "rerun", run: received?.run, [result?.stdin === undefined ? "input" : "stdin"]: input, edits }, "Running again…", step);
    if (refused) error = refused;
  }
  function saveEdit(e: SubmitEvent) {
    e.preventDefault();
    if (!editing || !result) return;
    const v = literal(editing.typed, editing.old, result.language, step?.vars.find((v) => v.name === editing!.name.replace(/\[.*/, ""))?.type);
    if ("error" in v) editing.error = v.error;
    else if (v.value === editing.old) editing = null;
    else rerun(exampleOf(result), withEdit(result.edits ?? [], (result.first ?? 0) + at, editing.name, v.value), at);
  }
  function undo(e: Edit) {
    if (result) rerun(exampleOf(result), withoutEdit(result.edits ?? [], e), Math.max(0, e.step - (result.first ?? 0)));
  }
  function saveInput(e: SubmitEvent) {
    e.preventDefault();
    if (inputTyped === null) return;
    if (result?.stdin !== undefined) rerun(inputTyped, [], 0);
    else if (inputTyped && !readableInput(inputTyped)) error = `Write the input like this: ${EXAMPLE}`;
    else if (inputTyped.trim()) rerun(inputTyped.trim(), [], 0); // other input, other steps: the changes do not carry over
  }
  function toggleInput() {
    inputTyped = inputTyped === null ? exampleOf(result) : null;
  }
  const focus = (el: HTMLInputElement | HTMLTextAreaElement) => { el.focus(); el.select(); };

  // Positions count the stops, not the steps.
  function go(to: number) {
    playing = false;
    editing = null;
    show(to);
  }
  function show(to: number) {
    if (!stops.length) return;
    at = stops[clampStep(to, stops.length)];
    tell();
  }
  function togglePlay() {
    if (!stops.length) return;
    editing = null;
    if (!playing && pos === stops.length - 1) show(0);
    playing = !playing;
  }
  function setEveryLine(all: boolean) {
    everyLine = all;
    show(Math.max(0, stops.findLastIndex((i) => i <= at)));
  }

  $effect(() => {
    if (!playing) return;
    const i = pos;
    const timer = setTimeout(() => {
      if (i + 1 < stops.length) show(i + 1);
      if (i + 2 >= stops.length) playing = false;
    }, stepDuration(now?.text ?? "", speed));
    return () => clearTimeout(timer);
  });

  // Scrolls the list only: scrollIntoView would move the whole page in a narrow window.
  function follow(box: HTMLElement | undefined, item: Element | null | undefined) {
    if (!box || !item) return;
    const b = box.getBoundingClientRect(), i = item.getBoundingClientRect();
    if (i.top < b.top) box.scrollTop += i.top - b.top;
    else if (i.bottom > b.bottom) box.scrollTop += i.bottom - b.bottom;
  }
  $effect(() => {
    if (pastOpen && pos >= 0) follow(pastBox, pastBox?.querySelector(".current"));
  });
  // ── The divider ──
  const resize = (to: number) => (split = Math.min(75, Math.max(25, to)));
  function drag(e: PointerEvent) {
    if (!both || !(e.currentTarget as HTMLElement).hasPointerCapture(e.pointerId)) return;
    const b = both.getBoundingClientRect();
    resize(((e.clientX - b.left) / b.width) * 100);
  }
  function dragKey(e: KeyboardEvent) {
    const by = { ArrowLeft: -3, ArrowRight: 3 }[e.key];
    if (!by) return;
    e.preventDefault();
    e.stopPropagation();
    resize(split + by);
  }

  function onkeydown(e: KeyboardEvent) {
    if (!editor && e.key === "Enter" && (e.ctrlKey || e.metaKey) && !e.defaultPrevented) {
      e.preventDefault();
      return runDraft();
    }
    if ((e.target as HTMLElement).isContentEditable) return;
    if (e.ctrlKey || e.metaKey || e.altKey || (e.target as HTMLElement).tagName === "SELECT") return;
    if (e.key === " " && (e.target as HTMLElement).closest("button, [role=button], summary")) return; // it presses that
    if ((e.target as HTMLElement).matches("input:not([type=range]), textarea")) {
      if (e.key === "Escape") { editing = null; inputTyped = null; }
      return;
    }
    const keys: Record<string, () => void> = {
      " ": togglePlay,
      l: () => go(pos + 1), ArrowRight: () => go(pos + 1),
      j: () => go(pos - 1), ArrowLeft: () => go(pos - 1),
      r: () => go(0), Home: () => go(0), End: () => go(stops.length - 1),
      e: () => setEveryLine(!everyLine),
      i: () => { if (editor) toggleInput(); },
    };
    const run = keys[e.key];
    if (!run || !steps.length) return;
    e.preventDefault();
    run();
  }
</script>

<svelte:window {onkeydown} />

{#snippet value(v: Value)}
  {#if !locked && !v.member && step?.line && canEdit(v.value, result?.language ?? "")}
    <button class="value" onclick={() => edit(v.name, v.value)} title="Change it and run from here">{readable(v.value)}</button>
  {:else}{readable(v.value)}{/if}
{/snippet}

{#snippet values(big: boolean)}
  <dl class={{ big }}>
    {#each vars as v}
      <div class={{ changed: v.changed && sameCall }}><dt title={v.type}>{v.name}</dt><dd>{@render value(v)}</dd></div>
    {/each}
  </dl>
{/snippet}

<div class="app">
  <header>
    <strong>CRIX</strong>
    {#if editor}
      {#if result}<span class="fn">{result.function}</span>{/if}
    {:else}
      {#if form && form.names.length > 1}
        <select class="fn" aria-label="Function to run" value={form.fn.name} onchange={(e) => write(onlyNamed({ ...draft, args: argsOf(form, form.values), fn: e.currentTarget.value }))}>
          {#each form.names as name}<option>{name}</option>{/each}
        </select>
      {:else if form}<span class="fn">{form.fn.name}</span>{/if}
      <select aria-label="Language" value={draft.language} onchange={(e) => { known = "reader"; write({ language: e.currentTarget.value }); }}>
        {#each Object.entries(LANGUAGES) as [id, name]}<option value={id}>{name}</option>{/each}
      </select>
    {/if}
    <span class="status" role="status">
      {#if !connected}Not connected to CRIX{:else if running}{status}{:else if editor && !result && !error}{status}{/if}
    </span>
    {#if running}<button onclick={() => post({ type: "cancel" })}>Stop</button>{/if}
    {#if !editor}
      <button onclick={() => runDraft(true)} title="Look for a small input on which it fails">Why does it fail?</button>
      <button class="play" onclick={() => runDraft()} title="Ctrl+Enter">Run <small>Ctrl ↵</small></button>
    {:else if result}
      <button disabled={locked} onclick={() => checkRun()} title="Look for a small input on which it fails">Why does it fail?</button>
      <button aria-pressed={inputTyped !== null} onclick={toggleInput} title="Try another example input (I)">Input</button>
    {/if}
  </header>

  {#if inputTyped !== null}
    <form class="input" onsubmit={saveInput}>
      <label for="example">Example input</label>
      {#if result?.stdin !== undefined}<textarea id="example" bind:value={inputTyped} use:focus rows="4" autocomplete="off" spellcheck="false"></textarea>
      {:else}<input id="example" bind:value={inputTyped} use:focus autocomplete="off" spellcheck="false" />{/if}
      <button class="play" disabled={locked || (!inputTyped.trim() && result?.stdin === undefined)}>Run</button>
    </form>
  {/if}

  <main bind:this={both} class={{ alone: editor }} style:--split="{split}%">
    {#if !editor}
      <section class="left" aria-label="Your answer">
        <div class="write">
          <CodeBox bind:this={writer} code={draft.code} language={draft.language} line={otherCode || running || error ? 0 : now?.line} marks={otherCode || running || error ? [] : causes.map((c) => c.line)} onchange={writeCode} onrun={() => runDraft()} />
        </div>
        <p id="code-keys" class="hidden">Ctrl+Enter runs it. To leave the code with the keyboard, press Escape, then Tab.</p>
        <form class="case" onsubmit={(e) => { e.preventDefault(); runDraft(); }}>
          {#if problem}<p class="problem" role="alert">{problem}</p>{/if}
          <TestCase {draft} onchange={write} />
          <details class="reference">
            <summary>Compare with a slow answer that is right</summary>
            <p>“Why does it fail?” then finds wrong outputs too, not only crashes and endless loops.</p>
            <textarea aria-label="An answer that is surely right" bind:value={reference} rows="5" placeholder="A brute force, in any of the languages" spellcheck="false"></textarea>
            <label><input type="checkbox" bind:checked={anyOrder} /> The output may come in any order</label>
          </details>
          <button class="hidden" tabindex="-1" aria-hidden="true">Run</button>
        </form>
      </section>
      <!-- svelte-ignore a11y_no_noninteractive_tabindex, a11y_no_noninteractive_element_interactions -->
      <div class="divider" role="separator" tabindex="0" aria-label="Width of the code" aria-orientation="vertical" aria-valuenow={Math.round(split)} aria-valuemin="25" aria-valuemax="75"
           onpointerdown={(e) => { e.preventDefault(); e.currentTarget.setPointerCapture(e.pointerId); }} onpointermove={drag} ondblclick={() => (split = 46)} onkeydown={dragKey}></div>
    {/if}

    <section class="right" aria-label="The run, step by step">
      {#if error}<pre class="error" role="alert">{error}</pre>{/if}
      {#if result?.check && !running && !error && !otherCode && !otherCase}
        <Finding {result} check={result.check} {causes} {at} {locked} onshow={(to = result.check?.step ?? 0) => { playing = false; at = clampStep(to, steps.length); if (!stops.includes(at)) everyLine = true; tell(); }}
                 onagain={checkRun} onback={example && (() => { draft = example!; mine = true; runDraft(); })} />
      {/if}
      {#if step}
        {#if (otherCode || otherCase) && !running}<p class="outdated">{otherCode ? "Code" : "Test case"} changed, press Run.</p>
        {:else if editor && outdated && !running}<p class="outdated">This is the run before your last change to the code. It cannot be edited.</p>{/if}
        <div class={["stage", { stale: running || !!error || otherCode || otherCase }]}>
          <div class="caption" aria-live="polite">
            <p class="narration">{now?.text || (now?.line ? `Line ${now.line} runs.` : " ")}</p>
            {#if now?.checks && now.checks.length > 1}
              <ul class="checks">
                {#each now.checks as c}
                  <li class={{ yes: c.yes }}><b>{c.yes ? "✓" : "✗"}</b> <code>{c.code}</code>{#if c.text !== c.code}<span>{c.text}</span>{/if}</li>
                {/each}
              </ul>
            {:else if now?.why}<p class="why">{now.why}</p>{/if}
            {#if now?.line && codeLines[now.line - 1]}
              <p class="line">line {now.line} <code>{codeLines[now.line - 1].trim()}</code></p>
            {/if}
            {#if editing}
              <form class="edit" onsubmit={saveEdit}>
                <label for="value">Set <code>{editing.name}</code> to</label>
                <input id="value" value={editing.typed} oninput={(e) => { if (editing) editing.typed = e.currentTarget.value; }} use:focus autocomplete="off" spellcheck="false" />
                <button class="play">Run from here</button>
                <button type="button" onclick={() => (editing = null)}>Cancel</button>
                {#if editing.error}<span role="alert">{editing.error}</span>{/if}
              </form>
            {/if}
          </div>
          <div class="draw">
            {#each drawn as [key, scenes] (key)}
              {@const name = scenes[0].title}
              <SceneView {scenes} extent={extents.get(name)!} {steps} {at} {groups} {story}
                         asTable={walked.has(name) && received?.steps[at].scenes.some((s) => s.title === name && s.layout !== "GRAPH") ? tables.has(name) : null}
                         ontable={(on) => { const t = new Set(tables); if (on) t.add(name); else t.delete(name); tables = t; }}
                         onshrink={enlarged.has(name) && !large.has(name) ? () => enlarge(name, false) : undefined}
                         onedit={editElement} />
            {/each}
          </div>
          {#if small.length}
            <ul class="small">
              {#each small as s (s.title)}
                <li><button onclick={() => enlarge(s.title, true)} title="Draw {s.title}"><b>{s.title}</b><code>{oneLine(s)}</code><span>{kindOf(s).split(",")[0]}</span></button></li>
              {/each}
            </ul>
          {/if}
          {#if vars.length}{@render values(!drawings.length)}{/if}
          {#if result?.edits?.length}
            <h3>Your changes</h3>
            <ul class="edits">
              {#each result.edits as e}
                <li>
                  {#if e.applied}
                    <span><code>{e.name} = {e.after || e.value}</code>{e.before ? ` (was ${e.before})` : ""}</span>
                  {:else}<span><code>{e.name}</code> could not be set to <code>{e.value}</code></span>{/if}
                  <button disabled={locked} onclick={() => undo(e)} title="Run without this change and those after it">Undo</button>
                </li>
              {/each}
            </ul>
          {/if}
          {#if calls.length > 1 && !calls.some((c) => c.node)}
            <h3>Calls under way</h3>
            <ol class="calls">{#each calls as c, i}<li class={{ current: i === calls.length - 1 }}>{c.label}</li>{/each}</ol>
          {/if}
          {#if output}<h3>Printed</h3><pre>{output}</pre>{/if}
          <details bind:open={pastOpen}>
            <summary>What happened so far</summary>
            {#if pastOpen}
              <ol class="past" bind:this={pastBox}>
                {#each stops.slice(0, pos + 1) as i, k (i)}
                  <li class={{ current: k === pos }}><button onclick={() => go(k)}>{story[i].text || `Line ${story[i].line} runs.`}</button></li>
                {/each}
              </ol>
            {/if}
          </details>
        </div>
        <footer>
          <button onclick={() => go(pos - 1)} disabled={pos === 0} title="J or ←">Back</button>
          <button class="play" onclick={togglePlay} title="Space">{playing ? "Pause" : "Play"}</button>
          <button onclick={() => go(pos + 1)} disabled={pos === stops.length - 1} title="L or →">Next</button>
          <input type="range" min="0" max={stops.length - 1} value={pos} style:--at="{stops.length > 1 ? (100 * pos) / (stops.length - 1) : 0}%" oninput={(e) => go(+e.currentTarget.value)} aria-label="Step" />
          <span class="count">{pos + 1} of {stops.length}</span>
          <select aria-label="Steps to show" title="E" value={everyLine} onchange={(e) => { setEveryLine(e.currentTarget.selectedIndex === 1); e.currentTarget.blur(); }}>
            <option value={false}>Key steps</option><option value={true}>Every line</option>
          </select>
          <select bind:value={speed} aria-label="Speed">
            <option value={0.6}>Slow</option><option value={1}>Normal</option><option value={2}>Fast</option><option value={4}>Very fast</option>
          </select>
        </footer>
      {:else if !error}
        <p class="empty">{running ? status : editor ? "Open an answer in your editor and run CRIX on it." : draft.code.trim() ? "Press Run to see it step by step." : "Paste your answer and press Run to see it step by step."}</p>
      {/if}
    </section>
  </main>
</div>

<style>
  .app { height: 100vh; display: flex; flex-direction: column; }
  header { flex: none; display: flex; align-items: center; gap: 22px; height: 60px; padding: 0 32px; border-bottom: 1px solid var(--line); }
  strong { font-size: 20px; font-weight: 600; }
  .fn { min-width: 0; overflow: hidden; text-overflow: ellipsis; font-weight: 500; color: var(--text); }
  .status { flex: 1; min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; color: var(--dim); }
  code, pre { font-family: var(--mono); font-size: 14px; }
  button, select { font: inherit; color: inherit; background: none; border: 0; border-radius: 0; padding: 0 4px; height: 40px; cursor: pointer; }
  select { max-width: 220px; color: var(--dim); }
  option { background: var(--bg); color: var(--text); }
  button:hover:not(:disabled), select:hover { color: var(--text); text-decoration: underline; text-underline-offset: 4px; }
  :global(:focus-visible) { outline: 2px solid var(--text); outline-offset: 2px; }
  button:disabled { opacity: 0.4; cursor: default; }
  button[aria-pressed="true"] { box-shadow: inset 0 -2px var(--text); }
  .play { flex: none; min-width: 84px; padding: 0 22px; background: var(--text); color: var(--bg); font-weight: 500; }
  .play:hover:not(:disabled) { color: var(--bg); text-decoration: none; opacity: 0.85; }
  small { margin-left: 6px; font-size: 13px; opacity: 0.6; }
  .hidden { position: absolute; width: 1px; height: 1px; margin: 0; padding: 0; overflow: hidden; clip-path: inset(50%); }

  main { flex: 1; min-height: 0; display: grid; grid-template-columns: minmax(0, var(--split)) 1px minmax(0, 1fr); }
  main.alone { grid-template-columns: minmax(0, 1fr); }
  .left, .right { position: relative; min-width: 0; min-height: 0; display: flex; flex-direction: column; }
  .write { flex: 1; min-height: 120px; padding-left: 8px; }
  .case { flex: none; max-height: 46%; overflow: auto; padding: 0 32px 16px; border-top: 1px solid var(--line); }
  .reference { padding-top: 12px; color: var(--dim); }
  .reference textarea { box-sizing: border-box; width: 100%; padding: 8px; border: 1px solid var(--line); background: none; color: var(--text); font: 14px/1.5 var(--mono); resize: vertical; }
  .reference p { margin: 8px 0; }
  .reference label { display: block; padding: 8px 0; }
  .input textarea { flex: 1; min-width: 0; border: 0; outline: 0; background: none; color: var(--text); font: 15px/1.5 var(--mono); resize: vertical; }
  .problem { margin: 12px 0 0; color: var(--error); }
  .divider { position: relative; background: var(--line); cursor: col-resize; touch-action: none; }
  .divider::before { content: ""; position: absolute; inset: 0 -5px; z-index: 2; }
  .divider:hover, .divider:active { background: var(--text); }

  .stage { flex: 1; min-height: 0; overflow: auto; padding: 0 32px 20px; transition: opacity 200ms; }
  .stale { opacity: 0.35; }
  .empty { margin: auto; padding: 32px; color: var(--dim); font-size: 24px; font-weight: 300; text-align: center; }
  .error { flex: 0 1 auto; margin: 24px 32px 0; padding: 14px 0; border-top: 1px solid var(--error); border-bottom: 1px solid var(--error); color: var(--error); white-space: pre-wrap; overflow: auto; }
  .outdated { flex: none; margin: 0; padding: 12px 32px; border-bottom: 1px solid var(--line); font-weight: 500; }
  /* Its height does not change with the text, so the picture stays put. */
  .caption { position: sticky; top: 0; z-index: 1; min-height: 138px; padding: 22px 0 12px; background: var(--bg); }
  .caption p { margin: 0; }
  .narration { font-size: 30px; line-height: 1.22; font-weight: 300; letter-spacing: -0.01em; text-wrap: balance; overflow-wrap: anywhere; }
  .why { padding-top: 6px; font-family: var(--mono); color: var(--dim); }
  .line { padding-top: 6px; color: var(--dim); font-size: 15px; }
  .line code { margin-left: 6px; color: var(--text); }
  .checks { display: flex; flex-wrap: wrap; gap: 6px 26px; list-style: none; margin: 8px 0 0; padding: 0; }
  .checks span { display: block; font: 14px var(--mono); color: var(--dim); }
  .checks b { color: var(--error); }
  .checks .yes b { color: var(--done); }
  .draw { display: flex; flex-wrap: wrap; align-items: flex-start; gap: 22px 48px; }
  .small { list-style: none; margin: 22px 0 0; padding: 0; border-top: 1px solid var(--line); }
  .small li { border-bottom: 1px solid var(--line); }
  .small button { display: flex; align-items: center; gap: 16px; width: 100%; padding: 0; text-align: left; }
  .small button:hover { background: var(--window); text-decoration: none; }
  .small b { flex: 0 0 90px; overflow: hidden; text-overflow: ellipsis; font-weight: 500; }
  .small code { flex: 1; min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; font-size: 15px; }
  .small span { color: var(--dim); }

  form.input { display: flex; align-items: center; gap: 16px; padding: 10px 32px; border-bottom: 1px solid var(--line); }
  .input input { flex: 1; min-width: 0; }
  .input input, .edit input { height: 40px; padding: 0 10px; border: 1px solid var(--text); border-radius: 0; background: none; color: inherit; font: 16px var(--mono); }
  .edit { display: flex; flex-wrap: wrap; align-items: center; gap: 10px; margin-top: 12px; }
  .edit input { width: 130px; }
  .edit span { flex-basis: 100%; color: var(--error); }
  h3 { margin: 18px 0 0; padding-bottom: 6px; border-bottom: 1px solid var(--text); font-size: 15px; font-weight: 500; }
  .edits { list-style: none; margin: 0; padding: 0; }
  .edits li { display: flex; align-items: center; justify-content: space-between; gap: 8px; border-bottom: 1px solid var(--line); }
  .value { height: auto; padding: 0; font: inherit; text-decoration: underline dotted var(--dim); text-underline-offset: 4px; }
  .value:hover:not(:disabled) { text-decoration: underline; }
  dl { display: flex; flex-wrap: wrap; gap: 4px 24px; margin: 0; padding: 14px 0; border-bottom: 1px solid var(--line); }
  dl div { display: flex; align-items: baseline; gap: 8px; max-width: 100%; }
  dt { color: var(--dim); }
  dd { margin: 0; overflow-wrap: anywhere; font: 500 15px var(--mono); }
  dl .changed dd { padding: 0 5px; margin: 0 -5px; background: var(--changed-bg); color: var(--changed); }
  .big { gap: 24px 48px; }
  .big div { flex-direction: column; gap: 0; }
  .big dd { font: 300 34px/1.2 var(--sans); }
  ol { margin: 0; padding: 0; list-style: none; }
  .calls li { padding: 5px 0; border-bottom: 1px solid var(--line); font: 14px var(--mono); }
  .calls .current { padding-left: 10px; box-shadow: inset 2px 0 var(--text); background: var(--window); }
  .right .stage pre { margin: 8px 0 0; white-space: pre-wrap; }
  details { padding: 12px 0; }
  summary { width: max-content; color: var(--dim); cursor: pointer; }
  summary:hover { color: var(--text); }
  .past { max-height: 300px; margin-top: 6px; overflow: auto; }
  .past button { width: 100%; height: auto; padding: 4px 0; text-align: left; color: var(--dim); }
  .past .current button { color: var(--text); font-weight: 500; }

  footer { flex: none; display: flex; align-items: center; gap: 16px; height: 60px; padding: 0 32px; border-top: 1px solid var(--line); background: var(--bg); }
  .count { white-space: nowrap; color: var(--dim); }
  input[type="range"] { flex: 1; min-width: 60px; height: 24px; margin: 0; appearance: none; background: linear-gradient(to right, var(--text) var(--at), var(--line) var(--at)) center / 100% 2px no-repeat; cursor: pointer; }
  input[type="range"]::-webkit-slider-thumb { appearance: none; width: 12px; height: 12px; background: var(--text); }
  input[type="range"]::-moz-range-thumb { width: 12px; height: 12px; border: 0; border-radius: 0; background: var(--text); }

  .right { container-type: inline-size; }
  @container (max-width: 640px) {
    footer { flex-wrap: wrap; justify-content: space-between; gap: 0 10px; height: auto; padding-top: 8px; padding-bottom: 8px; }
    footer input[type="range"] { order: -1; flex: 1 1 100%; }
  }
  @media (max-width: 800px) {
    .app { height: auto; min-height: 100vh; }
    header { gap: 12px; padding: 0 16px; }
    .status:empty { flex: 1; }
    small { display: none; }
    main, main.alone { display: block; }
    .divider { display: none; }
    .write { flex: none; height: 45vh; padding: 0; }
    .case { max-height: none; padding: 0 16px 16px; border-bottom: 1px solid var(--line); }
    .stage { overflow: visible; padding: 0 16px 20px; }
    .caption { position: static; }
    .narration { font-size: 25px; }
    .outdated { padding: 12px 16px; }
    .error { margin: 16px; }
    footer { position: sticky; bottom: 0; padding: 8px 16px; }
  }
  @media (prefers-reduced-motion: reduce) { .stage { transition: none; } }
</style>
