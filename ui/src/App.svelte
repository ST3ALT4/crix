<script lang="ts">
  import SceneView from "./SceneView.svelte";
  import { extentOf, type Extent } from "./layout";
  import { clampStep, stepDuration } from "./playback";
  import { STAGES, type Message, type Result } from "./protocol";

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
  let codeBox = $state<HTMLElement>();

  const steps = $derived(result?.steps ?? []);
  const step = $derived(steps[at]);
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
    } else if (m.type === "move") {
      go(at + m.by);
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
      await post({ type: "step", step: at, line: steps[at]?.line ?? 0 });
    }
    telling = false;
  }

  function go(to: number) {
    playing = false;
    show(to);
  }
  function show(to: number) {
    if (!steps.length) return;
    at = clampStep(to, steps.length);
    tell();
  }
  function togglePlay() {
    if (!steps.length) return;
    if (!playing && at === steps.length - 1) show(0);
    playing = !playing;
  }

  $effect(() => {
    if (!playing) return;
    const i = at;
    const timer = setTimeout(() => {
      if (i + 1 < steps.length) show(i + 1);
      if (i + 2 >= steps.length) playing = false;
    }, stepDuration(steps, i, speed));
    return () => clearTimeout(timer);
  });

  $effect(() => {
    if (showCode && step?.line) codeBox?.children[step.line - 1]?.scrollIntoView({ block: "nearest" });
  });

  function onkeydown(e: KeyboardEvent) {
    if (e.ctrlKey || e.metaKey || e.altKey || (e.target as HTMLElement).tagName === "SELECT") return;
    const keys: Record<string, () => void> = {
      " ": togglePlay,
      l: () => go(at + 1), ArrowRight: () => go(at + 1),
      j: () => go(at - 1), ArrowLeft: () => go(at - 1),
      r: () => go(0), Home: () => go(0), End: () => go(steps.length - 1),
      c: () => (showCode = !showCode),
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
    {#if result}<button aria-pressed={showCode} onclick={() => (showCode = !showCode)}>Code</button>{/if}
  </header>

  {#if error}<pre class="error" role="alert">{error}</pre>{/if}
  {#if result?.warning && !error}<pre class="error">{result.warning}</pre>{/if}

  {#if step}
    <main class={{ stale: running || !!error }}>
      {#if showCode}
        <div class="code" bind:this={codeBox}>
          {#each codeLines as text, i}
            <div class={{ now: step.line === i + 1 }}><span>{i + 1}</span>{text}</div>
          {/each}
        </div>
      {/if}
      <div class="stage">
        <p class="narration">{step.narration || " "}</p>
        {#each step.scenes as scene (scene.title)}
          <SceneView {scene} extent={extents.get(scene.title)!} />
        {/each}
      </div>
      <aside>
        <h3>Variables</h3>
        <dl>
          {#each step.vars as v}
            <dt title={v.type}>{v.name}</dt>
            <dd class={{ changed: v.changed }}>{v.value}</dd>
          {/each}
        </dl>
        {#if step.stack.length > 1}
          <h3>Calls</h3>
          <ol>{#each step.stack as f}<li>{f}</li>{/each}</ol>
        {/if}
        {#if output}<h3>Output</h3><pre>{output}</pre>{/if}
      </aside>
    </main>

    <footer>
      <button onclick={() => go(0)} title="First step (R)" aria-label="First step">⏮</button>
      <button onclick={() => go(at - 1)} disabled={at === 0} title="Back (J or ←)" aria-label="Back">◀</button>
      <button class="play" onclick={togglePlay} title="Space">{playing ? "Pause" : "Play"}</button>
      <button onclick={() => go(at + 1)} disabled={at === steps.length - 1} title="Forward (L or →)" aria-label="Forward">▶</button>
      <input type="range" min="0" max={steps.length - 1} value={at} oninput={(e) => go(+e.currentTarget.value)} aria-label="Step" />
      <span class="count">{at + 1} / {steps.length}</span>
      <select bind:value={speed} aria-label="Speed">
        {#each [0.5, 1, 2, 4] as s}<option value={s}>{s}×</option>{/each}
      </select>
    </footer>
  {:else if !error && editor && connected && !running}
    <p class="empty">Open an answer in your editor and run <code>:Crix</code>.</p>
  {/if}
</div>

<style>
  .app { height: 100vh; display: flex; flex-direction: column; }
  header, footer { display: flex; align-items: center; gap: 10px; padding: 8px 14px; background: var(--panel); }
  header { border-bottom: 1px solid var(--line); }
  footer { border-top: 1px solid var(--line); }
  .status { flex: 1; color: var(--dim); }
  code, pre, dl, .code, .count { font-family: var(--mono); font-size: 13px; }
  .count { white-space: nowrap; }
  button, select { font: inherit; color: inherit; background: var(--bg); border: 1px solid var(--line); border-radius: 5px; padding: 4px 10px; }
  button:hover:not(:disabled) { border-color: var(--accent); }
  button:disabled { opacity: 0.4; }
  button[aria-pressed="true"] { border-color: var(--accent); }
  .play { min-width: 72px; }
  input[type="range"] { flex: 1; min-width: 60px; accent-color: var(--accent); }
  .error { margin: 12px 14px 0; padding: 10px 12px; border: 1px solid var(--error); border-radius: 5px; color: var(--error);
           white-space: pre-wrap; max-height: 40vh; overflow: auto; flex: none; }
  .empty { margin: auto; color: var(--dim); }
  main { flex: 1; min-height: 0; display: flex; }
  .stale { opacity: 0.45; }
  .code { flex: 0 1 38%; overflow: auto; border-right: 1px solid var(--line); padding: 10px 0; white-space: pre; line-height: 1.55; }
  .code div { padding-right: 12px; min-width: max-content; }
  .code span { display: inline-block; width: 44px; padding-right: 12px; text-align: right; color: var(--dim); user-select: none; }
  .code .now { background: var(--window); box-shadow: inset 3px 0 var(--accent); }
  .stage { flex: 1; min-width: 0; overflow: auto; padding: 14px; }
  .narration { margin: 0 0 14px; font-size: 15px; min-height: 1.45em; }
  aside { flex: 0 0 240px; overflow: auto; border-left: 1px solid var(--line); padding: 12px 14px; }
  h3 { margin: 0 0 6px; font-size: 12px; color: var(--dim); font-weight: 600; }
  dl { display: grid; grid-template-columns: auto 1fr; gap: 3px 12px; margin: 0 0 16px; }
  dt { color: var(--dim); }
  dd { margin: 0; overflow-wrap: anywhere; }
  .changed { color: var(--changed); font-weight: 600; }
  ol { margin: 0 0 16px; padding-left: 20px; font-family: var(--mono); font-size: 13px; }
  aside pre { margin: 0; white-space: pre-wrap; }
  @media (max-width: 720px) {
    main { flex-direction: column; overflow: auto; }
    .code { flex: none; max-height: 35vh; border-right: 0; border-bottom: 1px solid var(--line); }
    .stage { flex: none; }
    aside { flex: none; border-left: 0; border-top: 1px solid var(--line); }
  }
</style>
