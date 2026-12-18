import assert from 'node:assert/strict';
import test from 'node:test';
import { AudioModulator } from './audio_modulator.mjs';
import { analyze, SIZE, BIN_HZ } from './audio_analyzer.mjs';
import { modulationVectors } from './fixtures/audio_modulator_vectors.mjs';

const audio = (rmsDbfs, dominantHz = null, peakDbfs = rmsDbfs) => ({ rmsDbfs, peakDbfs, dominantHz });
const step = (mod, timeMs, sample, extra) => mod.update(sample, { timeMs, session: 'a', ...extra });
const color = ({ r, g, b }) => [r, g, b];

test('portable reference vectors', () => {
  const mod = new AudioModulator(modulationVectors.settings);
  for (const row of modulationVectors.steps) {
    const [rms, peak] = row.db.map(db => db ?? -Infinity);
    const { mask, speed, brightness, r, g, b, fresh } = step(mod, row.time, audio(rms, row.hz, peak),
      { nowMs: row.now, discontinuity: row.gap });
    assert.deepEqual([mask, speed, brightness, r, g, b, fresh], row.expected);
  }
});

test('analyzer tones produce stable and distinct colors, with a smooth transition', () => {
  const tone = bin => analyze(Float32Array.from({ length: SIZE }, (_, i) =>
    0.5 * Math.sin(2 * Math.PI * bin * i / SIZE)));
  const low = tone(4), high = tone(100);
  assert.equal(low.dominantHz, 4 * BIN_HZ);
  const mod = new AudioModulator();
  const first = color(step(mod, 0, low));
  assert.deepEqual(color(step(mod, 20, low)), first);
  const middle = color(step(mod, 40, high));
  const target = color(step(new AudioModulator(), 0, high));
  assert.notDeepEqual(middle, first);
  assert.notDeepEqual(middle, target);
  assert.deepEqual(color(step(mod, 60, low, { frequencyValid: false })), middle);
  assert.deepEqual(color(step(mod, 80, audio(-Infinity))), middle);
});

test('volume, peak accents, configurable bounds and independent masks', () => {
  const mod = new AudioModulator({ minBrightness: 10, maxBrightness: 210, minSpeed: 20, maxSpeed: 220,
    attackMs: 0, releaseMs: 0, speedMs: 0, sensitivity: 2 });
  assert.equal(step(mod, 0, audio(-Infinity)).brightness, 10);
  const quiet = step(mod, 20, audio(-20));
  const accent = step(mod, 40, audio(-20, null, -8));
  assert.equal(quiet.speed, accent.speed);
  assert.ok(accent.brightness > quiet.brightness);
  for (const mask of [1, 2, 4, 0, 7]) {
    mod.configure({ mask });
    assert.equal(mod.snapshot().mask, mask);
  }
  const loud = step(mod, 60, audio(0));
  assert.equal(loud.brightness, 210);
  assert.equal(loud.speed, 220);
  assert.throws(() => mod.configure({ minSpeed: 221 }), RangeError);
  assert.equal(mod.snapshot().speed, 220);
});

test('attack and release follow elapsed audio time independently of call interval', () => {
  const mod = interval => {
    const m = new AudioModulator();
    step(m, 0, audio(-Infinity));
    for (let t = interval; t <= 100; t += interval) step(m, t, audio(0, 440));
    return m;
  };
  const fast = mod(10), slow = mod(50);
  assert.deepEqual(fast.snapshot(), slow.snapshot());
  const attack = step(new AudioModulator(), 0, audio(-Infinity));
  assert.equal(attack.brightness, 0);
  assert.ok(step(fast, 120, audio(-Infinity)).brightness > 200);
  assert.ok(step(fast, 1000, audio(-Infinity)).brightness < 10);
});

test('invalid and stale input, gap, new session and explicit reset', () => {
  const mod = new AudioModulator();
  step(mod, 0, audio(0, 8000));
  for (const invalid of [audio(NaN), audio(1), audio(-1, -6), audio(-1, null, -2), null]) {
    assert.equal(step(mod, 20, invalid).fresh, false);
  }
  assert.equal(step(mod, 20, audio(0), { nowMs: 1000 }).fresh, false);
  assert.equal(step(mod, 0, audio(0)).fresh, false);
  assert.equal(step(mod, 20, audio(-Infinity), { discontinuity: true }).brightness, 0);
  step(mod, 40, audio(0, 8000));
  assert.deepEqual(color(step(mod, 0, audio(-Infinity), { session: 'b' })), [255, 0, 0]);
  mod.reset();
  assert.equal(step(mod, 0, audio(-Infinity), { session: 'b' }).fresh, true);
});
