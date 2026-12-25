<script lang="ts">
  import CodeBox from "./CodeBox.svelte";
  import SceneView from "./SceneView.svelte";
  import { draftOf, EXAMPLE, fieldInput, inputInComment, readableInput, runMessage, sameCode, type Draft } from "./draft";
  import { canEdit, elementName, literal, withEdit, withoutEdit } from "./edit";
  import { walks, withGraphs } from "./graph";
  import { extentOf, type Extent } from "./layout";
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
  let showCode = $state(false);
  let everyLine = $state(false);
  // The value being changed, and the example input being changed.
  let editing = $state<{ name: string; old: string; typed: string; error: string } | null>(null);
  let inputTyped = $state<string | null>(null);
  let returnTo = -1; // the step to show when the changed run is back
  let codeBox = $state<HTMLElement>();
  // Without an editor the code is written here. What CRIX sends fills the
  // draft until the reader changes it; from then on it is theirs.
  let composing = $state(false);
  let draft = $state.raw<Draft>({ language: "python", code: "", input: "" });
  let mine = false;
  let sent: Draft | undefined; // the draft that was run last
  let known: "" | "crix" | "reader" = ""; // who chose the language; "" = guessed
  let given: Answer | undefined; // with the function CRIX was started with
  let greeted = false;
  let problem = $state(""); // why the draft was not run
  let writer = $state<{ focus: () => void }>();
  let pastBox = $state<HTMLElement>();

  const steps = $derived(result?.steps ?? []);
  const step = $derived(steps[at]);
  // The editor sent other code since: this result can be looked at, not changed.
  const outdated = $derived(!!received && received.run !== current);
  const story = $derived(result ? tellStory(result) : []);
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
      if (!m.editor && m.answer) {
        if (!given) given = m.answer;
        take(m.answer);
      }
      if (greeted) return; // the connection is back: the reader stays where they are
      greeted = true;
      showCode = composing = !m.editor;
      status = m.editor ? "Waiting for the editor…" : m.answer ? "Starting…" : "";
      if (composing && !m.answer) compose();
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
      if (received && !running && m.run === received.run && m.input === received.input && JSON.stringify(m.edits) === JSON.stringify(received.edits)) return;
      if (!editor) {
        take(m);
        // Not while the reader is already writing the next one.
        if ((!mine || draft === sent) && sameCode(draft, m) && m.steps.length && (running || !received)) composeOff();
      }
      running = false;
      error = "";
      received = m;
      editing = null;
      if (inputTyped !== null) inputTyped = m.input ?? "";
      at = clampStep(Math.max(0, returnTo), m.steps.length);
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
    write({ code, language: (!known && guessLanguage(code)) || draft.language });
  }
  function compose() {
    playing = false;
    editing = null;
    inputTyped = null;
    composing = true;
    requestAnimationFrame(() => writer?.focus());
  }
  function composeOff() {
    composing = false;
    problem = "";
    (document.activeElement as HTMLElement | null)?.blur(); // the keys are the steps' again
  }
  async function runDraft() {
    const run = runMessage(draft, given);
    problem = "problem" in run ? run.problem : "";
    if (!("message" in run)) return;
    sent = draft;
    returnTo = -1;
    error = "";
    running = true;
    status = "Starting…";
    problem = await post(run.message) ?? "";
    if (problem) running = false;
  }
  function onRunKey(e: KeyboardEvent) {
    if (e.key !== "Enter" || !(e.ctrlKey || e.metaKey) || e.defaultPrevented) return;
    e.preventDefault();
    runDraft();
  }

  // ── Changing values ──
  function edit(name: string, old: string) {
    playing = false;
    editing = { name, old, typed: old.replace(/^(['"])(.*)\1$/s, "$2"), error: "" };
  }
  const editElement = (scene: Scene, index: number | string, value: string) => {
    if (running || outdated || !result || !step || !calls.length || (early && !now?.known.has(scene.title))) return null;
    const name = elementName(scene, step, result.language, index, value);
    // The cells of a text are bare characters.
    const bare = /string|char/.test(scene.type) && !/^'/.test(value) && !/vector|Vec|list/.test(scene.type);
    return name && (() => edit(name, bare ? `'${value}'` : value));
  };
  async function rerun(input: string, edits: { step: number; name: string; value: string }[], step: number) {
    if (outdated) return;
    returnTo = step;
    editing = null;
    running = true;
    status = "Running again…";
    const problem = await post({ type: "rerun", run: received?.run, input, edits });
    if (problem) {
      running = false;
      error = problem;
      returnTo = -1;
    }
  }
  function saveEdit(e: SubmitEvent) {
    e.preventDefault();
    if (!editing || !result) return;
    const v = literal(editing.typed, editing.old, result.language, step?.vars.find((v) => v.name === editing!.name.replace(/\[.*/, ""))?.type);
    if ("error" in v) editing.error = v.error;
    else if (v.value === editing.old) editing = null;
    else rerun(result.input ?? "", withEdit(result.edits ?? [], (result.first ?? 0) + at, editing.name, v.value), at);
  }
  function undo(e: Edit) {
    if (result) rerun(result.input ?? "", withoutEdit(result.edits ?? [], e), Math.max(0, e.step - (result.first ?? 0)));
  }
  function saveInput(e: SubmitEvent) {
    e.preventDefault();
    if (inputTyped && !readableInput(inputTyped)) error = `Write the input like this: ${EXAMPLE}`;
    else if (inputTyped?.trim()) {
      if (received && sameCode(draft, received)) draft = { ...draft, input: fieldInput(draft.code, inputTyped.trim()) };
      rerun(inputTyped.trim(), [], 0); // other input, other steps: the changes do not carry over
    }
  }
  const focus = (el: HTMLInputElement) => { el.focus(); el.select(); };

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
    if (pos >= 0) follow(pastBox, pastBox?.querySelector(".current"));
  });
  $effect(() => {
    if (showCode && now?.line) follow(codeBox, codeBox?.children[now.line - 1]);
  });

  function onkeydown(e: KeyboardEvent) {
    if (composing) return onRunKey(e);
    if (e.ctrlKey || e.metaKey || e.altKey || (e.target as HTMLElement).tagName === "SELECT") return;
    if (e.key === " " && (e.target as HTMLElement).closest("button, [role=button]")) return; // it presses that
    if ((e.target as HTMLElement).matches("input:not([type=range])")) {
      if (e.key === "Escape") { editing = null; inputTyped = null; }
      return;
    }
    const keys: Record<string, () => void> = {
      " ": togglePlay,
      l: () => go(pos + 1), ArrowRight: () => go(pos + 1),
      j: () => go(pos - 1), ArrowLeft: () => go(pos - 1),
      r: () => go(0), Home: () => go(0), End: () => go(stops.length - 1),
      c: () => (showCode = !showCode),
      e: () => setEveryLine(!everyLine),
      i: () => (inputTyped = inputTyped === null ? result?.input ?? "" : null),
    };
    const run = keys[e.key];
    if (!run) return;
    e.preventDefault();
    run();
  }
</script>

<svelte:window {onkeydown} />

{#snippet value(v: Value)}
  {#if !running && !outdated && !v.member && step?.line && canEdit(v.value, result?.language ?? "")}
    <button class="value" onclick={() => edit(v.name, v.value)} title="Change it and run from here">{readable(v.value)}</button>
  {:else}{readable(v.value)}{/if}
{/snippet}

<div class="app">
  <header>
    <strong>CRIX</strong>
    {#if result}<code>{result.function}</code>{/if}
    <span class="status" role="status">
      {#if !connected}Not connected to CRIX{:else if running}{status}{:else if !result && !error}{status}{/if}
    </span>
    {#if running}<button onclick={() => post({ type: "cancel" })}>Stop</button>{/if}
    {#if composing && steps.length}
      <button onclick={composeOff}>Back to the steps</button>
    {:else if result && !composing}
      {#if !editor}<button onclick={compose}>Edit code</button>{/if}
      <div class="choice" role="group" aria-label="Steps to show">
        <button aria-pressed={!everyLine} onclick={() => setEveryLine(false)} title="Only the steps that matter (E)">Key steps</button>
        <button aria-pressed={everyLine} onclick={() => setEveryLine(true)} title="Every line that runs (E)">Every line</button>
      </div>
      <button aria-pressed={inputTyped !== null} onclick={() => (inputTyped = inputTyped === null ? result?.input ?? "" : null)} title="Try another example input (I)">Input</button>
      <button aria-pressed={showCode} onclick={() => (showCode = !showCode)} title="C">Code</button>
    {/if}
  </header>

  {#if inputTyped !== null}
    <form class="input" onsubmit={saveInput}>
      <label for="example">Example input</label>
      <input id="example" bind:value={inputTyped} use:focus autocomplete="off" spellcheck="false" />
      <button class="play" disabled={running || outdated || !inputTyped.trim()}>Run</button>
    </form>
  {/if}
  {#if error}<pre class="error" role="alert">{error}</pre>{/if}
  {#if outdated && !running && !composing}<p class="outdated">Below is the run before your last change to the code. It cannot be edited.</p>{/if}

  {#if !editor}
    <form class="compose" hidden={!composing} onsubmit={(e) => { e.preventDefault(); runDraft(); }}>
      <div class="write"><CodeBox bind:this={writer} code={draft.code} language={draft.language} onchange={writeCode} onrun={runDraft} /></div>
      {#if problem}<p class="problem" role="alert">{problem}</p>{/if}
      <div class="run">
        <label>Language
          <select value={draft.language} onchange={(e) => { known = "reader"; write({ language: e.currentTarget.value }); }}>
            {#each Object.entries(LANGUAGES) as [id, name]}<option value={id}>{name}</option>{/each}
          </select>
        </label>
        <label class="example">Example input
          <textarea rows="2" value={draft.input} oninput={(e) => write({ input: e.currentTarget.value })}
                    placeholder={inputInComment(draft.code) ? `From the comment: ${inputInComment(draft.code)}` : EXAMPLE} autocomplete="off" spellcheck="false"></textarea>
        </label>
        <button class="play" title="Ctrl+Enter">Run</button>
      </div>
      <p class="keys" id="code-keys">Ctrl+Enter runs it. To leave the code with the keyboard, press Escape, then Tab.</p>
    </form>
  {/if}

  {#if step && !composing}
    <main class={{ stale: running || !!error }}>
      {#if showCode}
        <div class="source">
          {#if !editor && received && !sameCode(draft, received)}<p class="unrun">The code box holds other code, which has not run yet.</p>{/if}
          <div class="code" bind:this={codeBox}>
            {#each codeLines as text, i}
              <div class={{ now: now?.line === i + 1 }}><span>{i + 1}</span>{text}</div>
            {/each}
          </div>
        </div>
      {/if}
      <div class="stage">
        <div class="caption" aria-live="polite">
          <p class="narration">{now?.text || (now?.line ? `Line ${now.line} runs.` : " ")}</p>
          {#if now?.checks && now.checks.length > 1}
            <ul class="checks">
              {#each now.checks as c}
                <li class={{ yes: c.yes }}><b>{c.yes ? "✓" : "✗"}</b> <code>{c.code}</code>{#if c.text !== c.code}<span>{c.text}</span>{/if}</li>
              {/each}
            </ul>
          {:else}<p class="why">{now?.why ?? ""}</p>{/if}
          {#if now?.line && codeLines[now.line - 1]}
            <p class="line"><span>line {now.line}</span><code>{codeLines[now.line - 1].trim()}</code></p>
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
        {#each drawings as [key, scenes] (key)}
          <SceneView {scenes} extent={extents.get(scenes[0].title)!} {steps} {at} {groups} {story}
                     asTable={walked.has(scenes[0].title) && received?.steps[at].scenes.some((s) => s.title === scenes[0].title && s.layout !== "GRAPH") ? tables.has(scenes[0].title) : null}
                     ontable={(on) => { const t = new Set(tables); if (on) t.add(scenes[0].title); else t.delete(scenes[0].title); tables = t; }}
                     onedit={editElement} />
        {/each}
        {#if !drawings.length}
          <dl class="big">
            {#each vars as v}
              <div class={{ changed: v.changed && sameCall }}><dt title={v.type}>{v.name}</dt><dd>{@render value(v)}</dd></div>
            {/each}
          </dl>
        {/if}
      </div>
      <aside>
        {#if vars.length && drawings.length}
          <h3>Values</h3>
          <dl>
            {#each vars as v}
              <div class={{ changed: v.changed && sameCall }}><dt title={v.type}>{v.name}</dt><dd>{@render value(v)}</dd></div>
            {/each}
          </dl>
        {/if}
        {#if result?.edits?.length}
          <h3>Your changes</h3>
          <ul class="edits">
            {#each result.edits as e}
              <li>
                {#if e.applied}
                  <span><code>{e.name} = {e.after || e.value}</code>{e.before ? ` (was ${e.before})` : ""}</span>
                {:else}<span><code>{e.name}</code> could not be set to <code>{e.value}</code></span>{/if}
                <button disabled={running || outdated} onclick={() => undo(e)} title="Run without this change and those after it">Undo</button>
              </li>
            {/each}
          </ul>
        {/if}
        {#if calls.length > 1 && !calls.some((c) => c.node)}
          <h3>Calls under way</h3>
          <ol class="calls">{#each calls as c, i}<li class={{ current: i === calls.length - 1 }}>{c.label}</li>{/each}</ol>
        {/if}
        {#if output}<h3>Printed</h3><pre>{output}</pre>{/if}
        <h3>What happened so far</h3>
        <ol class="past" bind:this={pastBox}>
          {#each stops.slice(0, pos + 1) as i, k (i)}
            <li class={{ current: k === pos }}><button onclick={() => go(k)}>{story[i].text || `Line ${story[i].line} runs.`}</button></li>
          {/each}
        </ol>
      </aside>
    </main>

    <footer>
      <button onclick={() => go(0)} disabled={pos === 0} title="R">Restart</button>
      <button onclick={() => go(pos - 1)} disabled={pos === 0} title="J or ←">Back</button>
      <button class="play" onclick={togglePlay} title="Space">{playing ? "Pause" : "Play"}</button>
      <button onclick={() => go(pos + 1)} disabled={pos === stops.length - 1} title="L or →">Next</button>
      <input type="range" min="0" max={stops.length - 1} value={pos} oninput={(e) => go(+e.currentTarget.value)} aria-label="Step" />
      <span class="count">Step {pos + 1} of {stops.length}</span>
      <select bind:value={speed} aria-label="Speed">
        <option value={0.6}>Slow</option><option value={1}>Normal</option><option value={2}>Fast</option><option value={4}>Very fast</option>
      </select>
    </footer>
  {:else if !error && editor && connected && !running}
    <p class="empty">Open an answer in your editor and run CRIX on it.</p>
  {/if}
</div>

<style>
  .app { height: 100vh; display: flex; flex-direction: column; }
  header, footer { display: flex; align-items: center; gap: 10px; padding: 9px 16px; background: var(--panel); }
  header { border-bottom: 1px solid var(--line); }
  footer { border-top: 1px solid var(--line); }
  .status { flex: 1; color: var(--dim); }
  code, pre, dl, .code, .calls { font-family: var(--mono); font-size: 14px; }
  button, select { font: inherit; color: inherit; background: var(--panel); border: 1px solid var(--line); border-radius: 7px; padding: 5px 13px; cursor: pointer; }
  button:hover:not(:disabled), select:hover { border-color: var(--accent); }
  :global(:focus-visible) { outline: 2px solid var(--accent); outline-offset: 2px; }
  button:disabled { opacity: 0.45; cursor: default; }
  button[aria-pressed="true"] { border-color: var(--accent); background: var(--window); }
  .choice { display: flex; }
  .choice button:first-child { border-radius: 7px 0 0 7px; }
  .choice button:last-child { border-radius: 0 7px 7px 0; margin-left: -1px; }
  .choice button[aria-pressed="true"] { position: relative; }
  .play { min-width: 84px; background: var(--accent); border-color: var(--accent); color: var(--on-accent); font-weight: 600; }
  input[type="range"] { flex: 1; min-width: 60px; accent-color: var(--accent); }
  .count { white-space: nowrap; font-variant-numeric: tabular-nums; }
  .error { margin: 12px 16px 0; padding: 10px 12px; border: 1px solid var(--error); border-radius: 7px; color: var(--error);
           white-space: pre-wrap; max-height: 40vh; overflow: auto; flex: none; }
  .outdated { margin: 10px 16px 0; color: var(--dim); }
  .empty { margin: auto; color: var(--dim); }
  main { flex: 1; min-height: 0; display: flex; }
  .stale { opacity: 0.45; }
  .compose { flex: 1; min-height: 0; display: flex; flex-direction: column; gap: 10px; padding: 14px 16px; }
  .compose[hidden] { display: none; }
  .compose p { margin: 0; }
  .write { flex: 1; min-height: 160px; border: 1px solid var(--line); border-radius: 7px; overflow: hidden; }
  .problem { color: var(--error); }
  .run { display: flex; align-items: flex-end; gap: 12px; }
  .run label { display: flex; flex-direction: column; gap: 4px; font-size: 13px; color: var(--dim); }
  .run select { font-size: 15px; color: var(--text); }
  .example { flex: 1; min-width: 0; }
  textarea { width: 100%; resize: vertical; font: 15px/1.4 var(--mono); color: var(--text); background: var(--bg); border: 1px solid var(--line); border-radius: 7px; padding: 5px 10px; }
  .keys { font-size: 13px; color: var(--dim); }
  .source { flex: 0 1 34%; min-width: 0; display: flex; flex-direction: column; border-right: 1px solid var(--line); background: var(--panel); }
  .unrun { margin: 0; padding: 8px 12px; border-bottom: 1px solid var(--line); font-size: 13px; color: var(--dim); }
  .code { flex: 1; min-height: 0; overflow: auto; padding: 12px 0; white-space: pre; line-height: 1.6; }
  .code div { padding-right: 12px; min-width: max-content; }
  .code span { display: inline-block; width: 44px; padding-right: 12px; text-align: right; color: var(--dim); user-select: none; }
  .code .now { background: var(--window); box-shadow: inset 3px 0 var(--accent); }
  .stage { flex: 1; min-width: 0; overflow: auto; padding: 0 22px 20px; }
  /* Its height does not change with the text, so the picture stays put. */
  .caption { position: sticky; top: 0; z-index: 1; min-height: 112px; padding: 14px 0 8px; margin-bottom: 8px; text-align: center; background: var(--bg); }
  .caption p { margin: 0; }
  .narration { font-size: 22px; line-height: 1.35; font-weight: 600; text-wrap: balance; }
  .why { font-family: var(--mono); font-size: 16px; color: var(--changed); min-height: 1.6em; padding-top: 2px; }
  .input { display: flex; align-items: center; gap: 10px; padding: 9px 16px; border-bottom: 1px solid var(--line); background: var(--panel); }
  .input input { flex: 1; min-width: 0; }
  input:not([type="range"]) { font: 15px var(--mono); color: inherit; background: var(--bg); border: 1px solid var(--line); border-radius: 7px; padding: 5px 10px; }
  .edit { display: flex; flex-wrap: wrap; justify-content: center; align-items: center; gap: 8px; margin-top: 10px; }
  .edit input { width: 130px; }
  .edit span { flex-basis: 100%; color: var(--error); }
  .edits { list-style: none; margin: 0 0 18px; padding: 0; font-size: 14px; }
  .edits li { display: flex; align-items: baseline; justify-content: space-between; gap: 8px; margin-bottom: 5px; }
  .edits button { padding: 1px 9px; font-size: 13px; }
  .value { padding: 0; border: 0; background: none; font: inherit; color: inherit; font-weight: 600; text-decoration: underline dotted var(--dim); text-underline-offset: 4px; }
  .checks { display: flex; flex-wrap: wrap; justify-content: center; gap: 6px; list-style: none; margin: 6px 0; padding: 0; font-size: 13px; }
  .checks li { padding: 2px 10px 3px; border: 1px solid var(--line); border-radius: 6px; background: var(--panel); }
  .checks span { display: block; font-family: var(--mono); color: var(--dim); }
  .checks b { color: var(--error); }
  .checks .yes b { color: var(--done); }
  .line { color: var(--dim); font-size: 13px; }
  .line code { margin-left: 8px; color: var(--text); }
  aside { flex: 0 0 290px; display: flex; flex-direction: column; overflow: auto; border-left: 1px solid var(--line); background: var(--panel); padding: 14px 16px 0; }
  h3 { margin: 0 0 7px; font-size: 13px; color: var(--dim); font-weight: 600; }
  dl { display: flex; flex-wrap: wrap; gap: 6px; margin: 0 0 18px; }
  dl div { display: flex; gap: 7px; padding: 3px 9px; border: 1px solid var(--line); border-radius: 6px; max-width: 100%; }
  dl .changed { border-color: var(--changed); background: var(--changed-bg); }
  .big { justify-content: center; gap: 16px; margin-top: 40px; }
  .big div { flex-direction: column; align-items: center; gap: 2px; min-width: 84px; padding: 10px 18px; background: var(--panel); }
  .big .changed { background: var(--changed-bg); }
  .big dd { font-size: 26px; }
  dt { color: var(--dim); }
  dd { margin: 0; overflow-wrap: anywhere; font-weight: 600; }
  ol { margin: 0 0 18px; padding: 0; list-style: none; }
  .calls li { padding: 3px 9px; border-left: 3px solid var(--line); }
  .calls .current { border-color: var(--accent); background: var(--window); }
  .past { flex: 1; min-height: 120px; overflow: auto; margin: 0 -16px; }
  .past button { width: 100%; border: 0; border-left: 3px solid transparent; border-radius: 0; background: none; padding: 5px 14px 5px 13px; text-align: left; font-size: 14px; line-height: 1.4; color: var(--dim); }
  .past button:hover { background: var(--bg); }
  .past .current button { color: var(--text); background: var(--window); border-color: var(--accent); }
  aside pre { margin: 0 0 18px; white-space: pre-wrap; }
  @media (max-width: 760px) {
    header, footer { flex-wrap: wrap; }
    main { flex-direction: column; overflow: auto; }
    .run { flex-wrap: wrap; }
    .example { flex-basis: 100%; order: -1; }
    .source { flex: none; max-height: 30vh; border-right: 0; border-bottom: 1px solid var(--line); }
    .stage { flex: none; overflow: visible; padding: 0 12px 16px; }
    .narration { font-size: 19px; }
    aside { flex: none; border-left: 0; border-top: 1px solid var(--line); }
    .past { max-height: 40vh; }
  }
</style>
