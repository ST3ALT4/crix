<script lang="ts">
  import { CELL_H, PILL_H, layoutCells, shorten, type Extent } from "./layout";
  import type { Scene } from "./protocol";

  let { scene, extent, onedit }: { scene: Scene; extent: Extent; onedit?: (index: number, value: string) => (() => void) | null } = $props();
  let width = $state(600);
  const at = $derived(layoutCells(scene, extent, width));
  const compared = (i: number) => scene.compare?.includes(i) ?? false;
</script>

<div bind:clientWidth={width}>
  <svg width={at.width} height={at.height} role="img" aria-label="{scene.title}, {at.cells.length} cells">
    {#each at.windows as w}
      <rect class="window" x={w.x} y={w.y} width={w.w} height={w.h} rx="8" />
    {/each}
    {#each scene.cells ?? [] as cell, i (i)}
      {@const edit = onedit?.(i, cell.value)}
      <!-- svelte-ignore a11y_no_noninteractive_tabindex -->
      <g role={edit ? "button" : undefined} tabindex={edit ? 0 : undefined} onclick={edit}
         onkeydown={edit ? (e) => { if (e.key === "Enter" || e.key === " ") { e.preventDefault(); edit(); } } : undefined}
         class={["cell", { editable: !!edit, changed: cell.changed, focus: scene.focus === i, compared: compared(i) }]}
         style:transform="translate({at.cells[i].x}px, {at.cells[i].y}px)">
        <title>{cell.label} {cell.value}{cell.prev ? ` (was ${cell.prev})` : ""}{edit ? ", click to change" : ""}</title>
        <rect width={at.cells[i].w} height={CELL_H} rx="5" />
        <text class="value" x={at.cells[i].w / 2} y={CELL_H / 2}>{shorten(cell.value)}</text>
        <text class="index" x={at.cells[i].w / 2} y={CELL_H + 12}>
          {cell.prev ? `was ${shorten(cell.prev, 8)}` : scene.layout === "ARRAY" ? i : ""}
        </text>
      </g>
    {/each}
    {#if at.arc}<path class="arc" d={at.arc.path} />{/if}
    {#each at.pills as p (p.key)}
      <g class="pill" style:transform="translate({p.x}px, {p.y}px)">
        <rect width={p.w} height={PILL_H} rx="4" />
        <text x={p.w / 2} y={PILL_H / 2}>{p.label}</text>
      </g>
    {/each}
  </svg>
</div>

<style>
  svg { display: block; margin: 0 auto; font-family: var(--mono); }
  text { text-anchor: middle; dominant-baseline: central; fill: var(--text); }
  .cell, .pill { transition: transform 260ms ease; }
  .cell rect { fill: var(--panel); stroke: var(--line); stroke-width: 1.5; transition: fill 200ms, stroke 200ms; }
  .value { font-size: 17px; }
  .index { font-size: 12px; fill: var(--dim); }
  .editable { cursor: pointer; }
  .editable:hover rect { stroke: var(--accent); }
  .focus rect { stroke: var(--accent); }
  .compared rect { stroke: var(--compare); stroke-width: 2.5; }
  .changed rect { fill: var(--changed-bg); stroke: var(--changed); stroke-width: 2.5; }
  .changed .index { fill: var(--changed); }
  .window { fill: var(--window); stroke: var(--accent); stroke-dasharray: 4 3; }
  .arc { fill: none; stroke: var(--compare); stroke-width: 2; }
  .pill rect { fill: var(--accent); }
  .pill text { fill: var(--on-accent); font-size: 13px; font-weight: 600; }
  @media (prefers-reduced-motion: reduce) { .cell, .pill { transition: none; } }
</style>
