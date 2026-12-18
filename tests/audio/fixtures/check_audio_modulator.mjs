import { AudioModulator } from '../audio_modulator.mjs';
import { modulationVectors } from './audio_modulator_vectors.mjs';

const modulator = new AudioModulator(modulationVectors.settings);
for (const [index, row] of modulationVectors.steps.entries()) {
  const [rmsDbfs, peakDbfs] = row.db.map(db => db ?? -Infinity);
  const { mask, speed, brightness, r, g, b, fresh } = modulator.update(
    { rmsDbfs, peakDbfs, dominantHz: row.hz },
    { session: 'a', timeMs: row.time, nowMs: row.now, discontinuity: row.gap }
  );
  const actual = JSON.stringify([mask, speed, brightness, r, g, b, fresh]);
  if (actual !== JSON.stringify(row.expected)) throw Error('Vector ' + index + ': ' + actual);
}
console.log('PASS ' + modulationVectors.steps.length + ' audio modulation vectors');
