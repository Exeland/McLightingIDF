import { RATE } from './audio_protocol.mjs';

export const SCENARIOS = ['silence', 'tone', 'single', 'rhythm', 'irregular', 'dense', 'intensity'];

export function syntheticPcm(name, seconds = 4) {
  const starts = {
    single: [0.6],
    rhythm: [0.5, 1, 1.5, 2, 2.5, 3, 3.5],
    irregular: [0.4, 0.78, 1.49, 1.82, 2.5, 3.33],
    dense: Array.from({ length: 28 }, (_, i) => 0.4 + i * 0.12)
  }[name] ?? [];
  return Int16Array.from({ length: Math.round(RATE * seconds) }, (_, index) => {
    const t = index / RATE;
    let value = 0;
    if (name === 'tone') value = 0.25 * Math.sin(2 * Math.PI * 1000 * t);
    if (name === 'intensity') value = Math.min(0.8, 0.05 + t * 0.22) * Math.sin(2 * Math.PI * 700 * t);
    for (const start of starts) {
      const elapsed = t - start;
      if (elapsed >= 0 && elapsed < 0.12) {
        value += 0.88 * Math.exp(-elapsed / 0.038) * Math.sin(2 * Math.PI * 75 * elapsed);
      }
    }
    return Math.max(-32768, Math.min(32767, Math.round(value * 32768)));
  });
}

export function asFloat(pcm) {
  return Float32Array.from(pcm, sample => sample / 32768);
}
