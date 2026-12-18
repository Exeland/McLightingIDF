import { readFileSync, writeFileSync } from 'node:fs';
import { SCENARIOS, syntheticPcm } from '../audio_scenarios.mjs';
import { pcmTrace } from '../audio_trace.mjs';

const dir = new URL('./', import.meta.url);
const options = { speed: true, brightness: true, color: true };
const simulation = { delayMs: 20, dropCommandEvery: 13, dropResponseEvery: 9 };
const vectors = SCENARIOS.map(name => {
  const file = 'modulation-002a-' + name + '.pcm';
  const url = new URL(file, dir);
  let pcm;
  if (process.argv.includes('--write')) {
    pcm = syntheticPcm(name, 2.4);
    const bytes = Buffer.alloc(pcm.length * 2);
    pcm.forEach((value, index) => bytes.writeInt16LE(value, index * 2));
    writeFileSync(url, bytes);
  } else {
    const bytes = readFileSync(url);
    pcm = Int16Array.from({ length: bytes.length / 2 }, (_, index) => bytes.readInt16LE(index * 2));
  }
  const { accents, commands, state } = pcmTrace(pcm, options, simulation);
  return { name, file, accents, commands, counters: state.stats, stop: state.reason };
});
const expected = new URL('modulation-002a-vectors.mjs', dir);
const moduleText = 'export const profile = ' + JSON.stringify({ rate: 48000, options, simulation }) +
  ';\nexport const vectors = [\n' + vectors.map(v => '  ' + JSON.stringify(v)).join(',\n') + '\n];\n';
if (process.argv.includes('--write')) writeFileSync(expected, moduleText);
else if (readFileSync(expected, 'utf8') !== moduleText) throw Error('Fixture mismatch');
