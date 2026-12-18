import { execFileSync } from 'node:child_process';
import assert from 'node:assert/strict';
import { GeneratorModel } from './audio_generator_model.mjs';
import { pcmTrace, traceBase } from './audio_trace.mjs';
import { syntheticPcm } from './audio_scenarios.mjs';

const executable = process.argv[2];
if (!executable) throw Error('Supply the compiled modulation_bank_oracle executable');
const target = ['speed', 'brightness', 'color'];
const type = ['set', 'ramp', 'pulse'];
const input = [];
const expected = [];
const model = new GeneratorModel(traceBase);
const trace = pcmTrace(syntheticPcm('irregular'), { brightness: true, color: true });
const operations = trace.commands.filter(([, body]) => body.mod)
  .map(([time, body]) => [Math.ceil(time / 30) * 30, body.mod]);
const add = { op: 'upsert', slot: 2, target: 'speed', type: 'pulse', mix: 'add',
  from: 0, peak: 100, attack_ms: 60, hold_ms: 60, release_ms: 150 };
operations.push(
  [4200, { op: 'remove', slot: 4 }],
  [4230, { op: 'upsert', slot: 7, target: 'speed', type: 'set', mix: 'replace', value: 230 }],
  [4260, add], [4380, add], [4440, { ...add, restart: true }],
  [4470, { op: 'upsert', slot: 3, target: 'brightness', type: 'set', mix: 'add', value: -255 }],
  [4530, { op: 'remove', slot: 7 }]
);
const triple = value => typeof value === 'number' ? [value, 0, 0] : [value.r, value.g, value.b];
for (let time = 0; time <= 4800; time += 30) {
  for (const [at, mod] of operations) {
    if (at !== time) continue;
    model.update(mod, time);
    if (mod.op === 'remove') input.push(['r', time, mod.slot]);
    else input.push(['u', time, mod.slot, type.indexOf(mod.type), target.indexOf(mod.target),
      Number(mod.mix === 'add'), Number(Boolean(mod.restart)), mod.duration_ms ?? mod.attack_ms ?? 0,
      mod.hold_ms ?? 0, mod.release_ms ?? 0, ...triple(mod.from ?? mod.value), ...triple(mod.to ?? mod.peak ?? mod.value)]);
  }
  input.push(['s', time]);
  const { speed, brightness, color } = model.sample(time);
  expected.push([speed, brightness, (color.r << 16) | (color.g << 8) | color.b].join(' '));
}
const actual = execFileSync(executable, {
  input: input.map(line => line.join(' ')).join('\n') + '\n', encoding: 'utf8'
}).trim().split(/\r?\n/);
assert.deepEqual(actual, expected);
console.log('PASS: ' + actual.length + ' simultaneous speed, brightness and RGB samples match C++ Bank');
