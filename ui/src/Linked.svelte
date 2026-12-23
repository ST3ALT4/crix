<script lang="ts">
  import { PILL_H } from "./layout";
  import { draw } from "./linked";
  import type { Scene, Step } from "./protocol";
  import type { Moment } from "./story";

  let { scenes, steps, at, groups, story }:
    { scenes: Scene[]; steps: Step[]; at: number; groups: Map<string, string>; story: Moment[] } = $props();
  let width = $state(600);
  let page = $state(700); // height of the window
  const d = $derived(draw(steps, at, groups, scenes, story));
  // Small drawings grow a little; large ones shrink to where the text is still readable, then scroll.
  const scale = $derived(Math.min(1.25, Math.max(0.6, Math.min(width / d.width, Math.max(0.85, (page - 390) / d.height)))));
  const uid = $props.id();
</script>

<svelte:window bind:innerHeight={page} />

{#if d.states}
  <ul class="legend">
    <li><i class="new"></i>not visited</li>
    <li><i class="here"></i>here now</li>
    <li><i class="waiting"></i>{d.states === "queue" ? `in ${scenes[0].walk?.queue}, to visit` : scenes[0].layout === "GRAPH" ? "waiting for a neighbour" : "waiting for a child"}</li>
    <li><i class="done"></i>done{#if d.badges.length}, <b>its answer</b>{/if}</li>
  </ul>
{/if}
<div class="fit" bind:clientWidth={width}>
  <svg width={d.width * scale} height={d.height * scale} viewBox="0 0 {d.width} {d.height}" role="img"
       aria-label="{scenes.map((s) => s.title).join(", ")}, {d.nodes.length} nodes">
    <defs>
      {#each ["plain", "changed", "onpath"] as kind}
        <marker id="{uid}-{kind}" class={kind} viewBox="0 0 8 8" refX="7" refY="4" markerWidth="6" markerHeight="6" orient="auto-start-reverse">
          <path d="M0,0 L8,4 L0,8 z" />
        </marker>
      {/each}
    </defs>
    {#each d.links as l (l.key)}
      <path class={["link", { faint: !l.shown, changed: l.changed, onpath: l.onPath }]} d={l.path} style:d="path('{l.path}')"
            marker-end={l.arrow ? `url(#${uid}-${l.changed ? "changed" : l.onPath ? "onpath" : "plain"})` : undefined} />
    {/each}
    {#each d.nodes as n (n.id)}
      <g class={["node", n.state, { faint: !n.shown, changed: n.changed }]} style:transform="translate({n.x}px, {n.y}px)">
        <title>{n.full}</title>
        <rect width={n.w} height={n.h} rx={d.round ? n.h / 2 : 6} />
        <text x={n.w / 2} y={n.h / 2}>{n.label}</text>
        {#if n.ends}<text class="end" x={n.w / 2} y={n.h + 12}>→ null</text>{/if}
      </g>
    {/each}
    {#each d.badges as b (b.id)}
      <g class="badge" style:transform="translate({b.x}px, {b.y}px)">
        <rect width={b.w} height={b.h} rx="6" />
        <text x={b.w / 2} y={b.h / 2}>{b.label}</text>
      </g>
    {/each}
    {#each d.pills as p (p.key)}
      <g class="pill" style:transform="translate({p.x}px, {p.y}px)">
        <rect width={p.w} height={PILL_H} rx="5" />
        <text x={p.w / 2} y={PILL_H / 2}>{p.label}</text>
      </g>
    {/each}
  </svg>
</div>

<style>
  .fit { overflow-x: auto; }
  svg { display: block; margin: 0 auto; font-family: var(--mono); }
  text { text-anchor: middle; dominant-baseline: central; fill: var(--text); font-size: 17px; }
  .node, .pill { transition: transform 350ms ease, opacity 200ms; }
  .node rect { fill: var(--panel); stroke: var(--dim); stroke-width: 1.6; transition: fill 250ms, stroke 250ms; }
  .node.new rect { stroke: var(--line); }
  .node.new text { fill: var(--dim); }
  .node.waiting rect { fill: var(--window); stroke: var(--accent); stroke-width: 2.4; }
  .node.here rect { fill: var(--accent); stroke: var(--accent); }
  .node.here text { fill: var(--on-accent); font-weight: 700; }
  .node.done rect { fill: var(--done-bg); stroke: var(--done); stroke-width: 2; }
  .node.changed rect { fill: var(--changed-bg); stroke: var(--changed); stroke-width: 2.6; }
  .node.changed text { fill: var(--text); }
  .node .end { font-size: 12px; fill: var(--dim); font-weight: 400; }
  .link { fill: none; stroke: var(--dim); stroke-width: 1.8; transition: d 350ms ease, opacity 200ms; }
  .link.onpath { stroke: var(--accent); stroke-width: 3.5; }
  .link.changed { stroke: var(--changed); stroke-width: 3; }
  marker path { fill: var(--dim); }
  marker.onpath path { fill: var(--accent); }
  marker.changed path { fill: var(--changed); }
  .faint { opacity: 0.28; }
  .pill rect { fill: var(--accent); }
  .pill text { fill: var(--on-accent); font-size: 13px; font-weight: 600; }
  .badge rect { fill: var(--done); }
  .badge text { fill: var(--panel); font-size: 13px; font-weight: 700; }
  .legend { display: flex; flex-wrap: wrap; justify-content: center; gap: 4px 18px; list-style: none; margin: 0 0 6px; padding: 0; font-size: 13px; color: var(--dim); }
  .legend li { display: flex; align-items: center; gap: 6px; }
  .legend b { background: var(--done); color: var(--panel); border-radius: 4px; padding: 0 5px; font-weight: 600; }
  i { width: 13px; height: 13px; border-radius: 50%; border: 2px solid var(--line); background: var(--panel); }
  i.here { background: var(--accent); border-color: var(--accent); }
  i.waiting { background: var(--window); border-color: var(--accent); }
  i.done { background: var(--done-bg); border-color: var(--done); }
  @media (prefers-reduced-motion: reduce) { .node, .pill, .link { transition: none; } }
</style>
