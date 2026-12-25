<script lang="ts">
  // The example input, with a box for each argument of the function.
  import { pasted } from "./args";
  import { argsOf, EXAMPLE, formOf, type Draft } from "./draft";

  let { draft, onchange }: { draft: Draft; onchange: (change: Partial<Draft>) => void } = $props();
  const form = $derived(formOf(draft));

  function set(values: string[]) {
    if (form) onchange({ args: argsOf(form, values) });
  }
  function paste(e: ClipboardEvent, at: number) {
    const values = form && pasted(e.clipboardData?.getData("text") ?? "", form.params, form.values, at);
    if (!values) return;
    e.preventDefault();
    set(values);
  }
</script>

<h2>Test case {#if form && form.params.length > 1}<span>paste a whole one into any box</span>{/if}</h2>
{#if form}
  <div class="args">
    {#each form.params as p, i (p.name)}
      <label>
        <span><b>{p.name}</b> {p.type}{p.optional ? " (optional)" : ""}</span>
        <input value={form.values[i]} title={form.values[i]} onpaste={(e) => paste(e, i)} autocomplete="off" spellcheck="false"
               oninput={(e) => set(form.values.map((v, k) => (k === i ? e.currentTarget.value : v)))} />
      </label>
    {:else}<p>{form.fn.name} takes no arguments.</p>{/each}
  </div>
{:else}
  <label>
    <span>{draft.code.trim() ? "No function found in the code yet" : "The arguments appear here once there is code"}</span>
    <input value={draft.input} oninput={(e) => onchange({ input: e.currentTarget.value, args: undefined })} placeholder={EXAMPLE} autocomplete="off" spellcheck="false" />
  </label>
{/if}

<style>
  h2 { display: flex; flex-wrap: wrap; justify-content: space-between; gap: 12px; margin: 0; padding: 12px 0 8px; border-bottom: 1px solid var(--text); font-size: 15px; font-weight: 500; }
  span { color: var(--dim); font-weight: 400; }
  .args { display: grid; grid-template-columns: repeat(auto-fit, minmax(min(210px, 100%), 1fr)); column-gap: 28px; }
  label { display: block; min-width: 0; padding: 8px 0 6px; border-bottom: 1px solid var(--line); cursor: text; }
  label:focus-within { box-shadow: inset 0 -2px var(--text); }
  label span { display: block; font-size: 13px; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
  b { margin-right: 4px; font-size: 15px; font-weight: 500; color: var(--text); }
  input { width: 100%; padding: 0; border: 0; outline: 0; background: none; color: var(--text); font: 16px/1.5 var(--mono); }
  p { margin: 0; padding: 10px 0; color: var(--dim); }
</style>
