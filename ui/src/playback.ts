import type { Step } from "./protocol";

const BASE_MS = 750;

// Longer on steps that write to a structure or enter / leave a call, shorter
// on steps that change nothing.
export function stepDuration(steps: Step[], i: number, speed: number): number {
  const s = steps[i];
  if (!s) return BASE_MS / speed;
  let weight = s.vars.some((v) => v.changed) ? 1 : 0.65;
  if (i > 0 && steps[i - 1].stack.length !== s.stack.length) weight = 1.45;
  const written = s.scenes.reduce((n, scene) => n + scene.cells.filter((c) => c.changed).length, 0);
  if (written) weight = written > 1 ? 1.85 : 1.45;
  return (BASE_MS * weight) / speed;
}

export const clampStep = (i: number, count: number) => Math.max(0, Math.min(count - 1, i));
