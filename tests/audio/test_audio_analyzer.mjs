import test from 'node:test';
import assert from 'node:assert/strict';
import { analyze, AudioAnalyzer, BIN_HZ, dbfs, SIZE } from './audio_analyzer.mjs';
import { decode, RATE } from './audio_protocol.mjs';
import { makeFrame } from './audio_mock_server.mjs';

const near = (actual, expected, tolerance) =>
  assert.ok(Math.abs(actual - expected) <= tolerance, actual + ' vs ' + expected);
const signal = tones => Float32Array.from({ length: SIZE }, (_, i) =>
  tones.reduce((sum, [hz, a]) => sum + a * Math.sin(2 * Math.PI * hz * i / RATE), 0));

test('silence', () => {
  const result = analyze(signal([]));
  assert.equal(result.dominantHz, null);
  assert.equal(result.rmsDbfs, -Infinity);
  assert.equal(result.peakDbfs, -Infinity);
  assert.ok(result.spectrum.every(value => value === -Infinity));
});

for (const hz of [100, 1000, 5000]) {
  test('sine ' + hz + ' Hz', t => {
    const result = analyze(signal([[hz, 0.5]]));
    near(result.dominantHz, hz, BIN_HZ / 2);
    near(result.peakDbfs, dbfs(0.5), 0.01);
    near(result.rmsDbfs, dbfs(0.5 / Math.SQRT2), 0.15);
    t.diagnostic(JSON.stringify({ dominantHz: result.dominantHz, rmsDbfs: result.rmsDbfs, peakDbfs: result.peakDbfs }));
  });
}
test('bin-centered mixture and spectrum amplitude', () => {
  const result = analyze(signal([[12 * BIN_HZ, 0.2], [40 * BIN_HZ, 0.5]]));
  near(result.spectrum[12], dbfs(0.2), 0.01);
  near(result.spectrum[40], dbfs(0.5), 0.01);
  near(result.rmsDbfs, dbfs(Math.hypot(0.2, 0.5) / Math.SQRT2), 0.01);
  assert.equal(result.dominantHz, 40 * BIN_HZ);
});
test('PCM analysis, 50% overlap and reset at gaps and session boundaries', () => {
  const analyzer = new AudioAnalyzer();
  const accept = (sequence, session = 1, flags = 0) => {
    const frame = makeFrame(Buffer.alloc(16, session), sequence, [[1000, 0.5]], flags);
    analyzer.accept(decode(Uint8Array.from(frame).buffer));
  };
  accept(0);
  accept(1);
  assert.equal(analyzer.result, null);
  accept(2);
  near(analyzer.result.dominantHz, 1000, BIN_HZ / 2);
  const result = analyzer.result;
  accept(3);
  assert.notEqual(analyzer.result, result);
  accept(5);
  assert.equal(analyzer.result, null);
  accept(6);
  accept(7);
  assert.ok(analyzer.result);
  accept(8, 1, 1);
  assert.equal(analyzer.result, null);
  accept(0, 2);
  assert.equal(analyzer.length, 960);
});
