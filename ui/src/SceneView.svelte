<script lang="ts">
  import Cells from "./Cells.svelte";
  import Grid from "./Grid.svelte";
  import Linked from "./Linked.svelte";
  import { markCells, splitEntry, type Extent } from "./layout";
  import { LINKED } from "./linked";
  import type { Scene, Step } from "./protocol";
  import type { Moment } from "./story";

  // One drawing: a structure, or several that share nodes.
  let { scenes, extent, steps, at, groups, story, asTable, ontable, onedit }:
    { scenes: Scene[]; extent: Extent; steps: Step[]; at: number; groups: Map<string, string>; story: Moment[];
      asTable: boolean | null; ontable: (on: boolean) => void;
      onedit: (scene: Scene, index: number | string, value: string) => (() => void) | null } = $props();
  const CELL_LAYOUTS = ["ARRAY", "STACK", "QUEUE", "MAP_SET"];
  const KINDS: Record<string, string> = {
    ARRAY: "array", GRID: "table", LINKED_LIST: "linked list", BINARY_TREE: "tree", NARY_TREE: "tree", GRAPH: "graph",
    STACK: "stack, the top is on the right", QUEUE: "queue, the front is on the left", HEAP: "heap, the top comes out first", MAP_SET: "lookup table",
  };
  const scene = $derived.by((): Scene => {
    const s = scenes[0];
    return { ...s, cells: s.cells && markCells(s, steps[at - 1]?.scenes.find((o) => o.title === s.title && o.layout === s.layout)) };
  });
  const path = $derived((story[at]?.calls ?? []).flatMap((c) => (c.cell ? [c.cell] : [])));
  const kind = $derived(scene.layout === "ARRAY" && /str|char/i.test(scene.type) && !/vec|list/i.test(scene.type) ? "text"
    : scene.layout === "MAP_SET" && scene.cells?.length && !scene.cells.some((c) => splitEntry(c.value)) ? "set of values" : KINDS[scene.layout]);
</script>

<section>
  <h2>{scenes.map((s) => s.title).join(", ")} <span>{kind ?? ""}</span>
    {#if asTable !== null}<button onclick={() => ontable(!asTable)}>{asTable ? "Show as graph" : "Show as table"}</button>{/if}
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
  section { margin: 0 0 26px; }
  h2 { margin: 0 0 8px; font: 600 16px var(--mono); text-align: center; }
  h2 span { color: var(--dim); font: 400 13px system-ui, sans-serif; margin-left: 4px; }
  button { margin-left: 10px; padding: 1px 9px; font: 13px system-ui, sans-serif; color: var(--accent); background: none; border: 1px solid var(--line); border-radius: 6px; cursor: pointer; }
  button:hover { border-color: var(--accent); }
  .note { color: var(--dim); margin: 4px 0 8px; text-align: center; }
  .values { display: flex; flex-wrap: wrap; justify-content: center; gap: 6px; }
  code { font-family: var(--mono); padding: 6px 10px; border: 1px solid var(--line); border-radius: 6px; background: var(--panel); overflow-wrap: anywhere; }
  .changed { border-color: var(--changed); background: var(--changed-bg); }
  ol { list-style: none; margin: 0 auto; padding: 0; max-width: 480px; font-family: var(--mono); font-size: 14px; }
  li { padding: 8px 12px; border: 1px solid var(--line); border-radius: 6px; background: var(--panel); margin-bottom: 5px; overflow-wrap: anywhere; }
  li:first-child { border-color: var(--accent); background: var(--window); }
</style>
