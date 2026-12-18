import { pcmTrace } from './audio_trace.mjs';
import { syntheticPcm } from './audio_scenarios.mjs';

for (const name of ['rhythm', 'dense']) {
  const pcm = syntheticPcm(name);
  for (const overlap of [false, true]) {
    const trace = pcmTrace(pcm, { overlap, accentIntervalMs: name === 'dense' ? 100 : 180 });
    const speed = trace.samples.filter(([time]) => time <= 4000);
    const lastPulse = trace.commands.findLast(([, , channel]) => channel === 'speed');
    const bases = trace.commands.filter(([, body]) => body.mod?.slot === 0);
    const returnAt = speed.find(([time, sample]) => {
      const base = bases.findLast(([sent]) => Math.ceil(sent / 30) * 30 <= time);
      return time >= lastPulse[0] + 90 && sample.speed === base?.[1].mod.value;
    })?.[0];
    console.log(JSON.stringify({ name, overlap, accents: trace.accents.length,
      confirmed: trace.state.stats.speed.confirmed, expired: trace.state.stats.speed.expired,
      peak: Math.max(...speed.map(([, sample]) => sample.speed)),
      directPeak: Math.max(...speed.map(([, , direct]) => direct?.speed ?? 0)),
      saturated: speed.filter(([, sample]) => sample.speed === 255).length,
      returnMs: returnAt ? returnAt - lastPulse[0] : null }));
  }
}
