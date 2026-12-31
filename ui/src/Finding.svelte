<script lang="ts">
  // What the search for a failing input found.
  import { exampleOf } from "./draft";
  import type { Check, Result } from "./protocol";

  let { result, check, locked, onshow, onagain, onback }: { result: Result; check: Check; locked: boolean; onshow: () => void; onagain: (what: { strict?: true; any_order?: true }) => void; onback?: () => void } = $props();
  const input = $derived(exampleOf(result));
  const lines = (n: number) => `${n} input${n === 1 ? "" : "s"}`;
  const parts = (text = "") => (text.match(/[^\s,[\]]+/g) ?? []).sort().join(" ");
  const reordered = $derived(check.how === "wrong" && parts(check.expected) === parts(check.got));
  const title = $derived(
    !check.found ? `No failing input found in ${lines(check.tried)}`
    : (check.how === "wrong" ? "Wrong output" : check.how === "crash" ? "It crashes" : "It does not end") + (check.example ? " on your example" : " on this input"));
</script>

<section class={["finding", { found: check.found }]} aria-label="Why it fails">
  <h2>{title}</h2>
  {#if check.found}
    {#if check.reason}<p class="reason">{check.line ? `Line ${check.line}: ` : ""}{check.reason}</p>{/if}
    <dl>
      <div><dt>Input</dt><dd><pre>{input.trimEnd() || "(nothing)"}</pre></dd></div>
      {#if check.how === "wrong"}
        <div><dt>Expected</dt><dd><pre>{check.expected?.trimEnd() || "(nothing)"}</pre></dd></div>
        <div><dt>Yours</dt><dd><pre class="got">{check.got?.trimEnd() || "(nothing)"}</pre></dd></div>
      {/if}
      {#if check.passes}<div><dt>Works with</dt><dd><pre>{check.passes.trimEnd()}</pre></dd></div>{/if}
    </dl>
    <p class="actions">
      <button class="show" onclick={onshow}>{check.how === "crash" ? "Show the crash" : check.how === "endless" ? "Show where it hangs" : "Show the step"}</button>
      {#if check.doubt}<button disabled={locked} onclick={() => onagain({ strict: true })}>This input is not allowed</button>{/if}
      {#if reordered}<button disabled={locked} onclick={() => onagain({ any_order: true })}>Any order is right</button>{/if}
      {#if onback && !check.example}<button disabled={locked} onclick={onback}>Back to my example</button>{/if}
    </p>
    {#if check.doubt}<p>{check.doubt} If the problem rules that out, it is no bug.</p>{/if}
  {:else if !check.compared}
    <p>It did not crash or hang. To find wrong outputs too, give CRIX a slow answer that is surely right.</p>
  {:else}
    <p>The bug may need a larger input or a special one. If a judge showed you the input that fails, put it in as the test case.</p>
  {/if}
  {#if check.note}<p>{check.note}</p>{/if}
</section>

<style>
  .finding { flex: none; max-height: 45%; overflow: auto; padding: 14px 32px 12px; border-bottom: 1px solid var(--line); border-left: 4px solid var(--line); }
  .found { border-left-color: var(--error); }
  h2 { margin: 0 0 6px; font-size: 17px; font-weight: 600; }
  .found h2 { color: var(--error); }
  p { margin: 6px 0; color: var(--dim); }
  .reason { color: var(--text); }
  dl { display: flex; flex-wrap: wrap; gap: 8px 36px; margin: 0; }
  div { min-width: 0; max-width: 100%; }
  dt { font-size: 13px; color: var(--dim); }
  dd { margin: 0; }
  pre { margin: 0; max-height: 9em; overflow: auto; font: 14px/1.45 var(--mono); }
  .got { color: var(--error); }
  .actions { display: flex; flex-wrap: wrap; gap: 8px 20px; }
  button { height: 34px; padding: 0 4px; border: 0; background: none; color: var(--dim); font: inherit; cursor: pointer; text-decoration: underline; text-underline-offset: 4px; }
  button:disabled { opacity: 0.4; cursor: default; }
  .show { color: var(--text); font-weight: 500; }
</style>
