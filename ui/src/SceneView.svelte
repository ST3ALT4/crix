<script lang="ts">
  import Cells from "./Cells.svelte";
  import type { Extent } from "./layout";
  import type { Scene } from "./protocol";

  let { scene, extent }: { scene: Scene; extent: Extent } = $props();
  const CELL_LAYOUTS = ["ARRAY", "STACK", "QUEUE", "MAP_SET"];
</script>

<section>
  <h2>{scene.title} <span>{scene.type}{scene.scope ? `, ${scene.scope}` : ""}</span></h2>
  {#if CELL_LAYOUTS.includes(scene.layout)}
    {#if scene.cells.length}<Cells {scene} {extent} />{:else}<p class="note">{scene.type.includes("*") ? "allocated memory, length not known" : "empty"}</p>{/if}
  {:else if scene.nodes}
    <p class="note">The web page cannot draw {scene.layout.toLowerCase().replaceAll("_", " ")} yet. Its values:</p>
    <div class="values">
      {#each scene.nodes as n}
        <code class={{ changed: n.changed }}>{n.pointers?.length ? `${n.pointers.join(", ")} → ` : ""}{n.label}</code>
      {/each}
    </div>
  {:else}
    <div class="values">
      {#each scene.cells as c}
        <code class={{ changed: c.changed }}>
          {c.label}{c.fields ? `: ${c.fields.map((f) => `${f.name} = ${f.value}`).join(", ")}` : ` = ${c.value}`}
        </code>
      {/each}
    </div>
  {/if}
  {#if scene.compareText}<p class="compare">{scene.compareText}</p>{/if}
</section>

<style>
  section { margin-bottom: 20px; }
  h2 { margin: 0 0 6px; font: 600 15px var(--mono); }
  h2 span { color: var(--dim); font-weight: 400; font-size: 12px; }
  .note { color: var(--dim); margin: 4px 0 8px; }
  .values { display: flex; flex-wrap: wrap; gap: 6px; }
  code { font-family: var(--mono); padding: 6px 10px; border: 1px solid var(--line); border-radius: 5px; background: var(--panel);
         overflow-wrap: anywhere; }
  .changed { border-color: var(--changed); background: var(--changed-bg); }
  .compare { color: var(--compare); font-family: var(--mono); font-size: 13px; margin: 4px 0; }
</style>
