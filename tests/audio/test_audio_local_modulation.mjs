import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import { checkModulation002A } from './fixtures/check_modulation_002a.mjs';
import { ModulationController } from './audio_local_controller.mjs';
import { GeneratorModel } from './audio_generator_model.mjs';
import { pcmTrace, traceBase } from './audio_trace.mjs';
import { syntheticPcm } from './audio_scenarios.mjs';

const frame = (timeMs, { intensity = 0.25, accentStrength = 0, dominantHz = 100, silent = false } = {}) =>
  ({ timeMs, intensity, accentStrength, dominantHz, silent });

function dispatch(controller, time, outcome = 'accepted') {
  const packet = controller.next(time);
  if (!packet || packet.close) return packet;
  assert.ok(controller.sent(packet, time));
  controller.settle(packet.id, outcome, time);
  return packet;
}

test('PCM fixtures and reference outputs', () => {
  assert.equal(checkModulation002A(name => {
    const bytes = readFileSync(new URL('./fixtures/' + name, import.meta.url));
    return Int16Array.from({ length: bytes.length / 2 }, (_, index) => bytes.readInt16LE(index * 2));
  }), 7);
});

test('quiet, constant tone, isolated, rhythmic, irregular, dense and changing intensity', () => {
  const traces = Object.fromEntries(['silence', 'tone', 'single', 'rhythm', 'irregular', 'dense', 'intensity']
    .map(name => [name, pcmTrace(syntheticPcm(name))]));
  assert.equal(traces.silence.accents.length, 0);
  assert.equal(traces.tone.accents.length, 0);
  assert.equal(traces.single.accents.length, 1);
  assert.equal(traces.rhythm.accents.length, 7);
  assert.equal(traces.irregular.accents.length, 6);
  assert.ok(traces.dense.accents.length > 7);
  assert.equal(traces.intensity.accents.length, 0);
  assert.ok(traces.intensity.samples.at(-20)[1].speed > traces.intensity.samples[10][1].speed);
  const localPeak = Math.max(...traces.single.samples.slice(0, -13).map(sample => sample[1].speed));
  const directPeak = Math.max(...traces.single.samples.map(sample => sample[2]?.speed ?? 0));
  assert.ok(localPeak > directPeak);
  assert.equal(traces.single.samples[90][1].speed, 32);
});

test('fresh stream silence versus PCM timeout, restart, and stale event accounting', () => {
  const c = new ModulationController();
  c.start(0, traceBase);
  c.ingest(frame(0, { accentStrength: 1 }), 0);
  assert.equal(dispatch(c, 0).body.mod.type, 'set');
  assert.equal(dispatch(c, 100).event.channel, 'speed');
  c.pcm(150);
  c.ingest(frame(150, { silent: true }), 150);
  c.pcm(340);
  assert.equal(c.next(350)?.close, undefined);
  assert.deepEqual(c.next(590), { close: 'pcm-timeout' });
  assert.equal(c.pcm(591), false);
  c.start(600, traceBase);
  c.ingest(frame(350, { accentStrength: 1 }), 600);
  assert.equal(c.snapshot().stats.speed.expired, 1);
  assert.equal(dispatch(c, 600).body.mod.type, 'set');
  assert.equal(c.snapshot().stats.speed.sent, 0);
});

test('active silence renews a live session and timeout stops all keepalives', () => {
  const trace = pcmTrace(syntheticPcm('silence', 1));
  assert.equal(trace.state.reason, 'pcm-timeout');
  assert.ok(trace.commands.some(([time, body]) => time >= 1000 && body.keepalive));
  assert.ok(trace.commands.every(([time]) => time < 1250));
  assert.deepEqual(trace.accents, []);
});

test('unacknowledged installation blocks first pulse and lost pulse is never replayed', () => {
  const c = new ModulationController({ pcmTimeoutMs: 2000, eventAgeMs: 500 });
  c.start(0, traceBase);
  c.ingest(frame(0, { accentStrength: 1 }), 0);
  assert.equal(dispatch(c, 0, 'unknown').body.mod.type, 'set');
  assert.equal(c.snapshot().slots[0].confirmed, null);
  assert.equal(dispatch(c, 100).body.keepalive, true);
  assert.equal(dispatch(c, 200).body.mod.type, 'set');
  const pulse = dispatch(c, 300, 'unknown');
  assert.equal(pulse.event.channel, 'speed');
  assert.equal(dispatch(c, 400)?.event, null);
  assert.equal(dispatch(c, 500)?.event ?? null, null);
  assert.deepEqual(c.snapshot().stats.speed,
    { formed: 1, sent: 1, confirmed: 0, displaced: 0, expired: 0, unknown: 1, cancelled: 0 });
});

test('brightness ceiling during base changes, including applied pulse with lost response', () => {
  const c = new ModulationController({ speed: false, brightness: true, maxBrightness: 100,
    smoothingMs: 50, pcmTimeoutMs: 2000 });
  const model = new GeneratorModel({ ...traceBase, brightness: 0 });
  c.start(0, traceBase);
  model.update(dispatch(c, 0).body.mod, 0);
  c.ingest(frame(100, { accentStrength: 1, intensity: 1 }), 100);
  const pulse = dispatch(c, 100, 'unknown');
  assert.equal(pulse.body.mod.peak, 64);
  model.update(pulse.body.mod, 120);
  assert.equal(dispatch(c, 200).body.keepalive, true);
  const increase = dispatch(c, 300);
  assert.equal(increase.body.mod.value, 36);
  model.update(increase.body.mod, 300);
  for (let now = 120; now <= 500; now += 30) assert.ok(model.sample(now).brightness <= 100);
  const released = dispatch(c, 500);
  assert.equal(released.body.mod.value, 100);
  c.configure({ maxBrightness: 20 });
  assert.equal(c.snapshot().brightnessLimitPending, true);
  assert.equal(dispatch(c, 600).body.mod.value, 20);
  assert.equal(c.snapshot().brightnessLimitPending, false);
});

test('continuous accents allow base and color updates at 10 Hz with one operation', () => {
  const c = new ModulationController({ brightness: true, color: true, accentIntervalMs: 0,
    colorIntervalMs: 300, pcmTimeoutMs: 300 });
  c.start(0, traceBase);
  const sent = [];
  for (let now = 0; now <= 2400; now += 20) {
    c.pcm(now);
    c.ingest(frame(now, { intensity: (now % 600) / 600, accentStrength: 1,
      dominantHz: now % 600 < 300 ? 100 : 4000 }), now);
    const packet = dispatch(c, now);
    if (!packet) continue;
    assert.ok(!sent.length || now - sent.at(-1)[0] >= 100);
    assert.ok(JSON.stringify({ realtime: true, session: 42, sequence: 2147483647, ...packet.body }).length <= 384);
    sent.push([now, packet.body.mod.type, packet.body.mod.slot]);
  }
  for (const slot of [0, 1, 4]) assert.ok(sent.filter(item => item[2] === slot).length > 2);
  assert.ok(sent.some(item => item[1] === 'pulse'));
  assert.ok(c.snapshot().stats.speed.displaced > 0);
});

test('RAMP uses bounded start estimate and retains possible color after missing response', () => {
  const c = new ModulationController({ speed: false, color: true, colorIntervalMs: 0, pcmTimeoutMs: 2000 });
  c.start(0, traceBase);
  c.ingest(frame(0, { dominantHz: 4000 }), 0);
  const first = c.next(0);
  assert.ok(c.sent(first, 0));
  c.settle(first.id, 'accepted', 70);
  c.ingest(frame(100, { dominantHz: 900 }), 100);
  const second = dispatch(c, 100, 'unknown');
  const firstTarget = first.body.mod.to;
  assert.ok(second.body.mod.from.b > 0 && second.body.mod.from.b < firstTarget.b);
  c.ingest(frame(200, { dominantHz: 200 }), 200);
  assert.equal(dispatch(c, 200).body.keepalive, true);
  assert.equal(dispatch(c, 300), null);
  const third = dispatch(c, 700).body.mod;
  for (const key of ['r', 'g', 'b']) assert.equal(third.from[key],
    Math.round((firstTarget[key] + second.body.mod.to[key]) / 2));
  c.ingest(frame(800, { dominantHz: null }), 800);
  assert.equal(dispatch(c, 800), null);
});

test('reserved slot conflicts, dual-slot overlap, expiry and saturation', () => {
  const c = new ModulationController({ brightness: true, color: true });
  c.start(0, { ...traceBase, occupied: [0, 1, 2, 3, 4, 5, 6, 7] });
  assert.deepEqual(c.snapshot().conflicts, ['speed', 'brightness', 'color']);
  assert.equal(dispatch(c, 0), null);
  const trace = pcmTrace(syntheticPcm('dense'), { overlap: true, accentIntervalMs: 100 });
  assert.deepEqual([...new Set(trace.commands.filter(([, , channel]) => channel === 'speed')
    .map(([, body]) => body.mod.slot))], [2, 5]);
  const model = new GeneratorModel(traceBase);
  model.update({ op: 'upsert', slot: 2, type: 'set', mix: 'add', target: 'speed', value: 255 }, 0);
  model.update({ op: 'upsert', slot: 3, type: 'set', mix: 'add', target: 'brightness', value: -255 }, 0);
  assert.deepEqual(model.sample(30), { ...traceBase, speed: 255, brightness: 0 });
});
