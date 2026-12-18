import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import { AudioAnalyzer } from './audio_analyzer.mjs';
import { AudioModulator } from './audio_modulator.mjs';
import { encodeAtagV3 } from './audio_direct_atag.mjs';
import { DirectCadence, directSnapshot } from './audio_direct_stream.mjs';
import { DirectLab } from './audio_direct_lab.mjs';
import { RATE, SAMPLES } from './audio_protocol.mjs';
import { vectors } from './fixtures/modulation-002a-vectors.mjs';

const token = Uint8Array.from({ length: 16 }, (_, index) => index * 17);
const base = { speed: 10, brightness: 20, color: { r: 30, g: 40, b: 50 } };
const sample = { speed: 120, brightness: 160, color: { r: 255, g: 128, b: 0 } };

test('canonical encoder matches the shared binary vector', () => {
  const fixtures = readFileSync(new URL('../direct_atag/vectors_v3.txt', import.meta.url), 'utf8');
  const hex = fixtures.split(/\r?\n/).find(line => line.startsWith('snapshot_7 7 ')).split(' ')[2];
  const bytes = encodeAtagV3(token, 1, sample);
  assert.ok(bytes instanceof Uint8Array);
  assert.equal(bytes.length, 35);
  assert.equal(Buffer.from(bytes).toString('hex'), hex);
  assert.throws(() => encodeAtagV3(token, 0x100000000, sample), RangeError);
  assert.throws(() => encodeAtagV3(token.slice(1), 1, sample), RangeError);
  assert.throws(() => encodeAtagV3(token, 1, { ...sample, speed: 256 }), RangeError);
});

test('zero or changed mask cannot start a Direct control stream', () => {
  assert.throws(() => new DirectLab(25, 250, base, {}, 0), RangeError);
  assert.throws(() => directSnapshot({ mask: 0 }), RangeError);
  assert.throws(() => directSnapshot({ mask: 3 }, 1), RangeError);
});

for (let mask = 1; mask <= 7; mask++) {
  test('complete snapshot with channel mask ' + mask, () => {
    const snapshot = directSnapshot({ mask, speed: 0, brightness: 255, r: 0, g: 255, b: 0 }, mask);
    const packet = encodeAtagV3(token, 0xffffffff, snapshot, mask);
    assert.deepEqual(Object.keys(snapshot), ['speed', 'brightness', 'color'].filter((_, bit) => mask & (1 << bit)));
    assert.deepEqual([...packet.slice(24)], [
      ...(mask & 1 ? [1, 1, 0] : []),
      ...(mask & 2 ? [2, 1, 255] : []),
      ...(mask & 4 ? [3, 3, 0, 255, 0] : [])
    ]);
    assert.equal(packet.length, [0, 27, 27, 30, 29, 32, 32, 35][mask]);
  });
}

for (const hz of [10, 25, 50]) {
  test('independent cadence at ' + hz + ' Hz', () => {
    const cadence = new DirectCadence(hz);
    const sends = [];
    cadence.start();
    for (let now = 0; now < 1000; now++) {
      if (now % 77 === 0) {
        cadence.pcm(now);
        cadence.update({ speed: now });
      }
      cadence.tick(now, current => sends.push([now, current.speed]));
    }
    assert.equal(sends.length, hz);
    assert.ok(sends.every(([now, speed], i) => now === 1000 / hz * i && speed === now - now % 77));
    cadence.pcm(1100);
    cadence.update({ speed: 255 });
    cadence.tick(1100, current => sends.push([1100, current.speed]));
    assert.equal(sends.length, hz + 1); // No catch-up datagrams.
    assert.deepEqual(sends.at(-1), [1100, 255]);
    cadence.tick(1350, () => assert.fail('sent after PCM timeout'));
    assert.equal(cadence.running, false);
  });
}

for (const fixture of vectors) {
  test('Direct with PCM ' + fixture.name, () => {
    const pcm = readFileSync(new URL('./fixtures/' + fixture.file, import.meta.url));
    const analyzer = new AudioAnalyzer();
    const modulator = new AudioModulator();
    const cadence = new DirectCadence(50);
    let transmitted = 0, position = 0, sequence = 0;
    cadence.start();
    for (; position < pcm.length / 2; position += SAMPLES) {
      const now = position * 1000 / RATE;
      const samples = Float32Array.from({ length: Math.min(SAMPLES, pcm.length / 2 - position) },
        (_, index) => pcm.readInt16LE(2 * (position + index)) / 32768);
      cadence.pcm(now);
      analyzer.accept({ session: 1, sequence: sequence++, position, state: 'running', samples }, (analysis, end) => {
        const result = modulator.update(analysis, { session: 1, timeMs: Number(end) * 1000 / RATE });
        if (result.fresh) cadence.update(directSnapshot(result));
      });
      cadence.tick(now, snapshot => {
        const packet = encodeAtagV3(token, ++transmitted, snapshot);
        assert.equal(packet.length, 35);
        assert.equal(packet[26], modulator.snapshot().speed);
        assert.equal(packet[29], modulator.snapshot().brightness);
      });
    }
    assert.ok(transmitted > 0);
    cadence.stop();
    cadence.tick(position * 1000 / RATE, () => assert.fail('sent after PCM stop'));
  });
}

test('one speed-only broadcast preserves both participants’ brightness and RGB', () => {
  const other = { speed: 200, brightness: 210, color: { r: 160, g: 170, b: 180 } };
  const mask = 1;
  const cadence = new DirectCadence(50);
  cadence.start();
  cadence.pcm(0);
  cadence.update(directSnapshot({ mask, speed: 120, brightness: 160, r: 255, g: 128, b: 0 }, mask));
  let sent = 0;
  for (const now of [0, 20]) {
    cadence.tick(now, snapshot => {
      const packet = encodeAtagV3(token, now / 20 + 1, snapshot, mask);
      sent++;
      assert.deepEqual([...packet.slice(24)], [1, 1, 120]);
      const applyBroadcast = permanent => ({ ...permanent, speed: packet[26] });
      assert.deepEqual(applyBroadcast(base), { ...base, speed: 120 });
      assert.deepEqual(applyBroadcast(other), { ...other, speed: 120 });
    });
  }
  assert.equal(sent, 2);
});

test('lab comparison keeps sending UDP while HTTP awaits its reply', () => {
  const lab = new DirectLab(50, 250, base,
    { delayMs: 65, dropCommandEvery: 3, dropResponseEvery: 2, duplicateEvery: 2, reorderEvery: 3 });
  for (let now = 0; now < 460; now += 20) {
    lab.cadence.pcm(now);
    lab.update({ mask: 7, speed: 120, brightness: 160, r: 255, g: 128, b: 0, fresh: true });
    lab.tick(now);
  }
  assert.equal(lab.udp.sent, 23);
  assert.equal(lab.udp.bytes, lab.udp.sent * 35);
  assert.ok(lab.udp.accepted > lab.http.accepted && lab.http.accepted > 0);
  assert.deepEqual(lab.udp.sample, sample);
});
