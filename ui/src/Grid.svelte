<script lang="ts">
  import { rowMarkers, shorten } from "./layout";
  import { changedCells } from "./linked";
  import type { Scene, Step } from "./protocol";

  let { scene, steps, at, path = [], onedit }: { scene: Scene; steps: Step[]; at: number; path?: string[]; onedit?: (id: string, value: string) => (() => void) | null } = $props();
  const cols = $derived(scene.cols ?? 0);
  const rows = $derived(Array.from({ length: scene.rows ?? 0 }, (_, r) => scene.nodes?.slice(r * cols, (r + 1) * cols) ?? []));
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
        <tr>
          <th class={{ on: rowLabel(scene, r) !== "" }} style:min-width="max(42px, calc({labelWidth}ch + 8px))">{rowLabel(scene, r) || r}</th>
          {#each row as cell, c}
            {@const edit = cell.label === "" ? null : onedit?.(cell.id, cell.label)}
            <td class={["cell", { none: cell.label === "", waiting: waiting.has(cell.id), changed: changed.has(cell.id), on: r === scene.focusRow && c === scene.focusCol }]} title={cell.label}>
              {#if edit}<button onclick={edit} title="{cell.label}, click to change">{shorten(cell.label, 8)}</button>{:else}{shorten(cell.label, 8)}{/if}
            </td>
          {/each}
        </tr>
      {/each}
    </tbody>
  </table>
</div>

<style>
  div { overflow-x: auto; }
  table { margin: 0 auto; border-collapse: separate; border-spacing: 4px; font-family: var(--mono); }
  th { color: var(--dim); font-weight: 400; font-size: 11px; padding: 2px 4px; white-space: nowrap; min-width: 42px; }
  th.on { color: var(--accent); font-weight: 700; }
  .cell { min-width: 48px; height: 44px; padding: 0 6px; text-align: center; background: var(--panel); font-size: 17px;
          border: 1.5px solid var(--line); border-radius: 5px; transition: background 200ms, border-color 200ms; }
  button { width: 100%; height: 100%; padding: 0; border: 0; background: none; color: inherit; font: inherit; cursor: pointer; }
  .cell:has(button:hover) { border-color: var(--accent); }
  .cell.none { visibility: hidden; }
  .cell.waiting { border-color: var(--accent); background: var(--window); }
  .cell.on { border-color: var(--accent); box-shadow: 0 0 0 2px var(--accent); }
  .cell.changed { border-color: var(--changed); background: var(--changed-bg); }
</style>
