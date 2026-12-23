// Long enough to read the sentence and look at the picture.
export const stepDuration = (text: string, speed: number) => (900 + 38 * text.length) / speed;

export const clampStep = (i: number, count: number) => Math.max(0, Math.min(count - 1, i));
