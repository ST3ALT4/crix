<script lang="ts">
  import { rowMarkers, shorten } from "./layout";
  import { changedCells } from "./linked";
  import type { Scene, Step } from "./protocol";

  let { scene, steps, at, path = [], onedit }: { scene: Scene; steps: Step[]; at: number; path?: string[]; onedit?: (id: string, value: string) => (() => void) | null } = $props();
  const rows = $derived(scene.rows ?? []);
  const cols = $derived(rows[0]?.length ?? 0);
  const changed = $derived(changedCells(steps, at, scene));
  // Cells whose calls are still under way; the last one is the current cell.
  const waiting = $derived(new Set(path.slice(0, -1)));
  const names = $derived(scene.focusNames ?? []);
  const rowLabel = (s: Scene, r: number) => {
    const at = rowMarkers(s).filter((m) => m.at === r).map((m) => m.label);
    return at.length ? `${at.join(", ")} = ${r}` : "";
  };
  // As wide as the longest label of the run, so that the table does not move.
  const labelWidth = $derived(Math.max(0, ...steps.flatMap((s) => s.scenes).filter((s) => s.title === scene.title)
    .flatMap((s) => rowMarkers(s).map((m) => rowLabel(s, m.at).length))));
</script>

<div>
  <table>
    <thead>
      <tr>
        <td></td>
        {#each { length: cols }, c}
          <th class={{ on: c === scene.focusCol }}>{c === scene.focusCol && names[1] ? `${names[1]} = ${c}` : c}</th>
        {/each}
      </tr>
    </thead>
    <tbody>
      {#each rows as row, r}
        <tr class={{ here: r === scene.focusRow && scene.focusCol === undefined && rowMarkers(scene).length === 1 }}>
          <th class={{ on: rowLabel(scene, r) !== "" }} style:min-width="max(42px, calc({labelWidth}ch + 8px))">{rowLabel(scene, r) || r}</th>
          {#each row as value, c}
            {@const id = `${r},${c}`}
            {@const edit = value === "" ? null : onedit?.(id, value)}
            <td class={["cell", { none: value === "", waiting: waiting.has(id), changed: changed.has(id), on: r === scene.focusRow && c === scene.focusCol }]} title={value}>
              {#if edit}<button onclick={edit} title="{value}, click to change">{shorten(value, 8)}</button>{:else}{shorten(value, 8)}{/if}
            </td>
          {/each}
        </tr>
      {/each}
    </tbody>
  </table>
</div>

<style>
  div { overflow-x: auto; padding: 2px; margin-left: -2px; }
  table { border-collapse: collapse; font-family: var(--mono); }
  th { padding: 2px 10px 2px 0; color: var(--dim); font: 12px var(--mono); text-align: left; white-space: nowrap; min-width: 24px; }
  thead th { padding: 2px 4px; text-align: center; }
  th.on { color: var(--text); font: 500 13px var(--sans); }
  .cell { min-width: 50px; height: 44px; padding: 0 6px; text-align: center; font-size: 17px; border: 1px solid var(--edge); transition: background 200ms; }
  button { width: 100%; height: 100%; padding: 0; border: 0; background: none; color: inherit; font: inherit; cursor: pointer; }
  .here .cell, .cell:has(button:hover) { background: var(--window); }
  .cell.none { visibility: hidden; }
  .cell.waiting { background: var(--window); outline: 1px solid var(--text); outline-offset: -1px; }
  .cell.on { outline: 2px solid var(--text); outline-offset: -1px; }
  .cell.changed { background: var(--changed-bg); color: var(--changed); font-weight: 600; outline: 2px solid var(--changed); outline-offset: -1px; }
</style>
