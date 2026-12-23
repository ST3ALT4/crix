<script lang="ts">
  import SceneView from "./SceneView.svelte";
  import { extentOf, type Extent } from "./layout";
  import { groupOf, groups as groupsOf, LINKED } from "./linked";
  import { clampStep, stepDuration } from "./playback";
  import { STAGES, type Message, type Result, type Scene } from "./protocol";
  import { stops as stopsOf, tell as tellStory } from "./story";

  const token = new URLSearchParams(location.search).get("token") ?? "";

  let result = $state.raw<Result | null>(null);
  let at = $state(0);
  let playing = $state(false);
  let speed = $state(1);
  let status = $state("Connecting…");
  let running = $state(false);
  let error = $state("");
  let connected = $state(false);
  let editor = $state(true);
  let showCode = $state(false);
  let everyLine = $state(false);
  let codeBox = $state<HTMLElement>();
  let pastBox = $state<HTMLElement>();

  const steps = $derived(result?.steps ?? []);
  const step = $derived(steps[at]);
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
    return [...out];
  });
  const readable = (value: string) => value.replace(/\b0x0+\b|\bNone\b/g, "null");
  // Plain values the picture does not show already.
  const early = $derived(["c", "cpp", "rust"].includes(result?.language ?? ""));
  const vars = $derived.by(() => {
    const drawn = new Set((step?.scenes ?? []).flatMap((s) => [s.title, ...(s.nodes ?? []).flatMap((n) => n.pointers ?? [])]));
    return (step?.vars ?? []).filter((v) => !v.outer && !drawn.has(v.name) && v.name !== "this" && v.name !== "self" && v.name !== "_"
      && (!early || now?.known.has(v.name)) && !/^([{<]|\[\[|0x0*[1-9a-f])/.test(v.value));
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
    if (m.type === "hello") {
      editor = m.editor;
      showCode = !m.editor;
      status = m.editor ? "Waiting for the editor…" : "Starting…";
    } else if (m.type === "stage") {
      running = true;
      playing = false;
      error = "";
      status = STAGES[m.stage] ?? m.stage;
    } else if (m.type === "error") {
      running = false;
      error = m.message;
    } else if (m.type === "step") {
      at = clampStep(m.step, steps.length);
      if (!story[at]?.key) everyLine = true;
    } else if (m.type === "move") {
      go(pos + m.by);
    } else if (m.type === "result") {
      running = false;
      error = "";
      result = m;
      at = 0;
      if (!m.steps.length) error = "The answer ran, but no step of it was recorded.";
      else tell();
    }
  }

  $effect(() => {
    const events = new EventSource(`/events?token=${encodeURIComponent(token)}`);
    events.onopen = () => (connected = true);
    events.onerror = () => (connected = false);
    events.onmessage = (e) => receive(JSON.parse(e.data));
    return () => events.close();
  });

  const post = (m: object) =>
    fetch("/message", { method: "POST", headers: { "X-Crix-Token": token }, body: JSON.stringify(m) }).catch(() => {});

  // Tells the editor where we are: one message at a time, always ending on the latest step.
  let told = -1;
  let telling = false;
  async function tell() {
    if (telling) return;
    telling = true;
    told = -1;
    while (told !== at) {
      told = at;
      await post({ type: "step", step: at, line: now?.line ?? 0, text: now?.text ?? "" });
    }
    telling = false;
  }

  // Positions count the stops, not the steps.
  function go(to: number) {
    playing = false;
    show(to);
  }
  function show(to: number) {
    if (!stops.length) return;
    at = stops[clampStep(to, stops.length)];
    tell();
  }
  function togglePlay() {
    if (!stops.length) return;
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

  $effect(() => {
    if (pos >= 0) pastBox?.querySelector(".current")?.scrollIntoView({ block: "nearest" });
  });
  $effect(() => {
    if (showCode && now?.line) codeBox?.children[now.line - 1]?.scrollIntoView({ block: "nearest" });
  });

  function onkeydown(e: KeyboardEvent) {
    if (e.ctrlKey || e.metaKey || e.altKey || (e.target as HTMLElement).tagName === "SELECT") return;
    const keys: Record<string, () => void> = {
      " ": togglePlay,
      l: () => go(pos + 1), ArrowRight: () => go(pos + 1),
      j: () => go(pos - 1), ArrowLeft: () => go(pos - 1),
      r: () => go(0), Home: () => go(0), End: () => go(stops.length - 1),
      c: () => (showCode = !showCode),
      e: () => setEveryLine(!everyLine),
    };
    const run = keys[e.key];
    if (!run) return;
    e.preventDefault();
    run();
  }
</script>

<svelte:window {onkeydown} />

<div class="app">
  <header>
    <strong>CRIX</strong>
    {#if result}<code>{result.function}</code>{/if}
    <span class="status" role="status">
      {#if !connected}Not connected to CRIX{:else if running}{status}{:else if !result && !error}{status}{/if}
    </span>
    {#if running}<button onclick={() => post({ type: "cancel" })}>Stop</button>{/if}
    {#if result}
      <div class="choice" role="group" aria-label="Steps to show">
        <button aria-pressed={!everyLine} onclick={() => setEveryLine(false)} title="Only the steps that matter (E)">Key steps</button>
        <button aria-pressed={everyLine} onclick={() => setEveryLine(true)} title="Every line that runs (E)">Every line</button>
      </div>
      <button aria-pressed={showCode} onclick={() => (showCode = !showCode)} title="C">Code</button>
    {/if}
  </header>

  {#if error}<pre class="error" role="alert">{error}</pre>{/if}
  {#if result?.warning && !error}<pre class="error">{result.warning}</pre>{/if}

  {#if step}
    <main class={{ stale: running || !!error }}>
      {#if showCode}
        <div class="code" bind:this={codeBox}>
          {#each codeLines as text, i}
            <div class={{ now: now?.line === i + 1 }}><span>{i + 1}</span>{text}</div>
          {/each}
        </div>
      {/if}
      <div class="stage">
        <div class="caption" aria-live="polite">
          <p class="narration">{now?.text || (now?.line ? `Line ${now.line} runs.` : " ")}</p>
          <p class="why">{now?.why ?? ""}</p>
          {#if now?.line && codeLines[now.line - 1]}
            <p class="line"><span>line {now.line}</span><code>{codeLines[now.line - 1].trim()}</code></p>
          {/if}
        </div>
        {#each drawings as [key, scenes] (key)}
          <SceneView {scenes} extent={extents.get(scenes[0].title)!} {steps} {at} {groups} {story} />
        {/each}
        {#if !drawings.length}
          <dl class="big">
            {#each vars as v}
              <div class={{ changed: v.changed && sameCall }}><dt title={v.type}>{v.name}</dt><dd>{readable(v.value)}</dd></div>
            {/each}
          </dl>
        {/if}
      </div>
      <aside>
        {#if vars.length && drawings.length}
          <h3>Values</h3>
          <dl>
            {#each vars as v}
              <div class={{ changed: v.changed && sameCall }}><dt title={v.type}>{v.name}</dt><dd>{readable(v.value)}</dd></div>
            {/each}
          </dl>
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
    <p class="empty">Open an answer in your editor and run <code>:Crix</code>.</p>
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
  .empty { margin: auto; color: var(--dim); }
  main { flex: 1; min-height: 0; display: flex; }
  .stale { opacity: 0.45; }
  .code { flex: 0 1 34%; overflow: auto; border-right: 1px solid var(--line); background: var(--panel); padding: 12px 0; white-space: pre; line-height: 1.6; }
  .code div { padding-right: 12px; min-width: max-content; }
  .code span { display: inline-block; width: 44px; padding-right: 12px; text-align: right; color: var(--dim); user-select: none; }
  .code .now { background: var(--window); box-shadow: inset 3px 0 var(--accent); }
  .stage { flex: 1; min-width: 0; overflow: auto; padding: 0 22px 20px; }
  /* Its height does not change with the text, so the picture stays put. */
  .caption { position: sticky; top: 0; z-index: 1; min-height: 112px; padding: 14px 0 8px; margin-bottom: 8px; text-align: center; background: var(--bg); }
  .caption p { margin: 0; }
  .narration { font-size: 22px; line-height: 1.35; font-weight: 600; text-wrap: balance; }
  .why { font-family: var(--mono); font-size: 16px; color: var(--changed); min-height: 1.6em; padding-top: 2px; }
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
    .code { flex: none; max-height: 30vh; border-right: 0; border-bottom: 1px solid var(--line); }
    .stage { flex: none; overflow: visible; padding: 0 12px 16px; }
    .narration { font-size: 19px; }
    aside { flex: none; border-left: 0; border-top: 1px solid var(--line); }
    .past { max-height: 40vh; }
  }
</style>
