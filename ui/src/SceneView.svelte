<script lang="ts">
  import Cells from "./Cells.svelte";
  import Grid from "./Grid.svelte";
  import Linked from "./Linked.svelte";
  import { kindOf, markCells, widthOf, type Extent } from "./layout";
  import { LINKED } from "./linked";
  import type { Scene, Step } from "./protocol";
  import type { Moment } from "./story";

  // One drawing: a structure, or several that share nodes.
  let { scenes, extent, steps, at, groups, story, asTable, ontable, onshrink, onedit }:
    { scenes: Scene[]; extent: Extent; steps: Step[]; at: number; groups: Map<string, string>; story: Moment[];
      asTable: boolean | null; ontable: (on: boolean) => void; onshrink?: () => void;
      onedit: (scene: Scene, index: number | string, value: string) => (() => void) | null } = $props();
  const CELL_LAYOUTS = ["ARRAY", "STACK", "QUEUE", "MAP_SET"];
  const scene = $derived.by((): Scene => {
    const s = scenes[0];
    return { ...s, cells: s.cells && markCells(s, steps[at - 1]?.scenes.find((o) => o.title === s.title && o.layout === s.layout)) };
  });
  const path = $derived((story[at]?.calls ?? []).flatMap((c) => (c.cell ? [c.cell] : [])));
</script>

<section style:flex-basis={CELL_LAYOUTS.includes(scene.layout) && scene.cells?.length ? `${widthOf(extent) - 16}px` : LINKED.includes(scene.layout) ? "100%" : "auto"}>
  <h2>{scenes.map((s) => s.title).join(", ")} <span>{kindOf(scene)}</span>
    {#if asTable !== null}<button onclick={() => ontable(!asTable)}>{asTable ? "Show as graph" : "Show as table"}</button>{/if}
    {#if onshrink}<button onclick={onshrink}>Shrink</button>{/if}
  </h2>
  {#if scene.total}<p class="note">Only the first {(scene.rows ?? scene.cells ?? scene.nodes ?? []).length} of {scene.total} {scene.rows ? "rows" : "values"} are shown.</p>{/if}
  {#if CELL_LAYOUTS.includes(scene.layout)}
    {#if scene.cells?.length}<Cells {scene} {extent} onedit={(i, value) => onedit(scene, i, value)} />
    {:else}<p class="note">{scene.type.includes("*") ? "allocated memory, length not known" : "empty"}</p>{/if}
  {:else if scene.layout === "GRAPH" && !scene.nodes?.length}
    <p class="note">empty</p>
  {:else if LINKED.includes(scene.layout)}
    <Linked {scenes} {steps} {at} {groups} {story} />
  {:else if scene.layout === "GRID"}
    {#if scene.rows?.length}<Grid {scene} {steps} {at} {path} onedit={(id, value) => onedit(scene, id, value)} />{:else}<p class="note">empty</p>{/if}
  {:else if scene.layout === "RECURSION"}
    <ol>
      {#each scene.cells as c}<li><strong>{c.label}</strong> {c.value}</li>{/each}
    </ol>
  {:else}
    <div class="values">
      {#each scene.cells as c}
        <code class={{ changed: c.changed }}>
          {c.label}{c.fields ? `: ${c.fields.map((f) => `${f.name} = ${f.value}`).join(", ")}` : ` = ${c.value}`}
        </code>
      {/each}
    </div>
  {/if}
</section>

<style>
  section { min-width: 0; max-width: 100%; }
  h2 { margin: 0 0 6px; font-size: 16px; font-weight: 500; white-space: nowrap; }
  h2 span { margin-left: 4px; color: var(--dim); font-weight: 400; }
  button { margin-left: 10px; padding: 0; border: 0; background: none; font: 400 14px var(--sans); color: var(--dim); text-decoration: underline; text-underline-offset: 3px; cursor: pointer; }
  button:hover { color: var(--text); }
  .note { color: var(--dim); margin: 4px 0 8px; }
  .values { display: flex; flex-wrap: wrap; gap: 6px; }
  code { font-family: var(--mono); padding: 6px 10px; border: 1px solid var(--edge); overflow-wrap: anywhere; }
  .changed { border-color: var(--changed); background: var(--changed-bg); }
  ol { list-style: none; margin: 0; padding: 0; max-width: 480px; font-family: var(--mono); font-size: 14px; }
  li { padding: 8px 0; border-bottom: 1px solid var(--line); overflow-wrap: anywhere; }
  li:first-child { box-shadow: inset 2px 0 var(--text); padding-left: 10px; background: var(--window); }
</style>
