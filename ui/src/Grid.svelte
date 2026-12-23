<script lang="ts">
  import { shorten } from "./layout";
  import { changedCells } from "./linked";
  import type { Scene, Step } from "./protocol";

  let { scene, steps, at, path = [] }: { scene: Scene; steps: Step[]; at: number; path?: string[] } = $props();
  const cols = $derived(scene.cols ?? 0);
  const rows = $derived(Array.from({ length: scene.rows ?? 0 }, (_, r) => scene.nodes?.slice(r * cols, (r + 1) * cols) ?? []));
  const changed = $derived(changedCells(steps, at, scene));
  // Cells whose calls are still under way; the last one is the current cell.
  const waiting = $derived(new Set(path.slice(0, -1)));
  const names = $derived(scene.focusNames ?? []);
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
          <th class={{ on: r === scene.focusRow }}>{r === scene.focusRow && names[0] ? `${names[0]} = ${r}` : r}</th>
          {#each row as cell, c}
            <td class={["cell", { none: cell.label === "", waiting: waiting.has(cell.id), changed: changed.has(cell.id), on: r === scene.focusRow && c === scene.focusCol }]} title={cell.label}>
              {shorten(cell.label, 8)}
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
  .cell.none { visibility: hidden; }
  .cell.waiting { border-color: var(--accent); background: var(--window); }
  .cell.on { border-color: var(--accent); box-shadow: 0 0 0 2px var(--accent); }
  .cell.changed { border-color: var(--changed); background: var(--changed-bg); }
</style>
