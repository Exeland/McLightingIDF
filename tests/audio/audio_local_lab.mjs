import { AudioAnalyzer } from './audio_analyzer.mjs';
import { MusicAnalysis } from './audio_music_analysis.mjs';
import { DirectLab } from './audio_direct_lab.mjs';
import { AudioModulator, MOD_SPEED, MOD_BRIGHTNESS, MOD_COLOR } from './audio_modulator.mjs';
import { ModulationController, LOCAL_DEFAULTS } from './audio_local_controller.mjs';
import { GeneratorModel, SimulatedTransport } from './audio_generator_model.mjs';
import { asFloat, SCENARIOS, syntheticPcm } from './audio_scenarios.mjs';
import { RATE, SAMPLES } from './audio_protocol.mjs';

const element = id => document.getElementById(id);
const optionLabels = {
  speed: 'Скорость', brightness: 'Яркость', color: 'Цвет', overlap: 'Два слота скорости',
  minSpeed: 'Мин. скорость', maxSpeed: 'Макс. скорость', fixedSpeed: 'Фиксированная скорость',
  minBrightness: 'Мин. яркость', maxBrightness: 'Макс. яркость',
  speedPeak: 'Пик скорости', brightnessPeak: 'Пик яркости', attackMs: 'Нарастание, мс',
  holdMs: 'Удержание, мс', releaseMs: 'Затухание, мс', accentIntervalMs: 'Интервал акцентов, мс',
  eventAgeMs: 'Срок события, мс', pcmTimeoutMs: 'Таймаут PCM, мс',
  sensitivity: 'Чувствительность', silenceDbfs: 'Порог тишины, dBFS',
  colorDurationMs: 'Переход цвета, мс', colorIntervalMs: 'Интервал цвета, мс',
  colorThreshold: 'Порог смены цвета', smoothingMs: 'Сглаживание, мс'
};
const inputs = {};
for (const [key, value] of Object.entries(LOCAL_DEFAULTS)) {
  const label = document.createElement('label');
  label.textContent = optionLabels[key] + ' ';
  const input = document.createElement('input');
  input.type = typeof value === 'boolean' ? 'checkbox' : 'number';
  input.step = 'any';
  if (typeof value === 'boolean') input.checked = value;
  else if (value !== null) input.value = value;
  else input.placeholder = 'По интенсивности';
  inputs[key] = input;
  label.append(input);
  element('labOptions').append(label);
}
const scenarioLabels = ['Тишина', 'Постоянный тон', 'Одиночный удар', 'Ритм',
  'Нерегулярные удары', 'Частые удары', 'Рост интенсивности'];
SCENARIOS.forEach((value, index) => {
  element('labScenario').add(new Option(scenarioLabels[index], value));
});
element('labScenario').value = 'rhythm';

const charts = [
  ['Скорость', [['speed', '#165c97']]],
  ['Яркость', [['brightness', '#795000']]],
  ['RGB', [['r', '#ba2536'], ['g', '#008345'], ['b', '#164fca']]]
].map(([title, series]) => {
  const name = document.createElement('h3');
  name.textContent = title;
  const canvas = document.createElement('canvas');
  canvas.width = 800;
  canvas.height = 120;
  canvas.setAttribute('aria-label', title);
  element('labPlots').append(name, canvas);
  return { canvas, series };
});

let generation = 0;
let audioContext;
let source;
let current;
const base = { speed: 100, brightness: 100, color: { r: 255, g: 0, b: 0 } };

function closeAudio() {
  if (source) source.stop();
  source = null;
  if (audioContext) void audioContext.close();
  audioContext = null;
}

function stop() {
  generation++;
  if (current) {
    current.direct?.cadence.stop();
    current.direct?.tick(current.now);
    current.controller.stop();
    current.transport.tick(current.now);
    render(current);
  }
  closeAudio();
  element('labRun').disabled = false;
  element('labStop').disabled = true;
}

element('labStop').onclick = stop;
window.addEventListener('pagehide', stop);

async function wavData(file, context) {
  const bytes = await file.arrayBuffer();
  const header = new DataView(bytes);
  if (header.byteLength < 12 || header.getUint32(0) !== 0x52494646 || header.getUint32(8) !== 0x57415645)
    throw Error('Выберите файл RIFF/WAVE.');
  const decoded = await context.decodeAudioData(bytes);
  const mono = context.createBuffer(1, decoded.length, RATE);
  const mix = mono.getChannelData(0);
  for (let channel = 0; channel < decoded.numberOfChannels; channel++) {
    const samples = decoded.getChannelData(channel);
    for (let index = 0; index < samples.length; index++) mix[index] += samples[index] / decoded.numberOfChannels;
  }
  return mono;
}

function plot(chart, history, accents, now) {
  const { canvas, series } = chart;
  const ctx = canvas.getContext('2d');
  const begin = Math.max(0, now - 6000);
  const x = t => (t - begin) * canvas.width / 6000;
  ctx.clearRect(0, 0, canvas.width, canvas.height);
  ctx.strokeStyle = '#aaa';
  for (const t of accents) {
    if (t < begin) continue;
    ctx.beginPath();
    ctx.moveTo(x(t), 0);
    ctx.lineTo(x(t), canvas.height);
    ctx.stroke();
  }
  for (const [key, color] of series) {
    ctx.strokeStyle = color;
    for (const [index, dash] of [[1, []], [2, [4, 4]]]) {
      ctx.setLineDash(dash);
      ctx.beginPath();
      for (const [t, local, direct] of history) {
        const sample = index === 1 ? local : direct;
        const value = sample?.[key] ?? sample?.color?.[key];
        if (t >= begin && value !== undefined) ctx.lineTo(x(t), (255 - value) * (canvas.height - 1) / 255);
      }
      ctx.stroke();
    }
  }
  ctx.setLineDash([]);
}

function render(run) {
  const { controller, transport, now, history, accents, journal } = run;
  const snapshot = controller.snapshot();
  for (const chart of charts) plot(chart, history, accents, now);
  const slots = transport.model.slots.map((slot, index) => {
    const status = snapshot.slots?.[index];
    if (!status) return index + ' · ' + (slot?.spec.type ?? '—');
    const show = record => record ? record.mod.op + '/' + (record.mod.type ?? '—') : '—';
    return index + ' · ' + (slot?.spec.type ?? '—') + ' · передано ' + show(status.transmitted) +
      ' · подтверждено ' + show(status.confirmed) + ' · неизвестно ' + status.uncertain.length;
  });
  const statLabels = ['сформировано', 'передано', 'подтверждено', 'вытеснено', 'просрочено',
    'ответ неизвестен', 'отменено'];
  for (const [name, stats] of Object.entries(snapshot.stats)) {
    slots.push(optionLabels[name] + ' · ' + Object.values(stats).map((count, i) =>
      (snapshot.slots ? statLabels[i] : ['сформировано', 'передано адаптеру', 'отправлено', 'отброшено', 'просрочено', 'вытеснено', 'отменено', 'ошибка отправки'][i]) + ' ' + count).join(' · '));
  }
  element('labComparison').textContent = [run].map(({ name, applied, latency }) =>
    name + ' · применено акцентов ' + applied + ' · средняя задержка ' +
    (applied ? (latency / applied).toFixed(1) + ' мс' : '—')).join('\n');
  element('labDirectLegend').hidden = !run.direct;
  element('labLocalLegend').hidden = Boolean(run.direct);
  if (run.direct) {
    const { udp, http } = run.direct;
    element('labComparison').textContent = [['Direct UDP ATAG v3', udp], ['Direct HTTP', http]]
      .map(([name, { sent, accepted, bytes }]) => name + ' · TX ' + sent + ' · RX ' + accepted + ' · ' + bytes + ' B')
      .join('\n');
  }
  element('labSlots').textContent = run.direct ?
    JSON.stringify({ UDP: run.direct.udp.sample, HTTP: run.direct.http.sample }, null, 2) : slots.join('\n');
  element('labLog').hidden = Boolean(run.direct);
  element('labLogTitle').hidden = Boolean(run.direct);
  element('labLog').textContent = run.direct ? '' : journal.join('\n');
  element('labStatus').textContent = run.direct ?
    (run.direct.cadence.running ? (now / 1000).toFixed(2) + ' с' : 'PCM остановлен') :
    snapshot.reason ?
    ({ stopped: 'Остановлено', 'pcm-timeout': 'Поток PCM завершён', 'unresolved-delivery': 'Нет подтверждений доставки' }[snapshot.reason] ?? snapshot.reason) :
    (run.silent ? 'Активный поток · тишина' : 'Активный поток') + ' · ' + (now / 1000).toFixed(2) + ' с';
}

element('labRun').onclick = async () => {
  stop();
  current = null;
  const token = generation;
  element('labRun').disabled = true;
  element('labStop').disabled = false;
  try {
    const config = Object.fromEntries(Object.entries(inputs).map(([key, input]) => [key,
      input.type === 'checkbox' ? input.checked : (key === 'fixedSpeed' && !input.value ? null : input.valueAsNumber)]));
    const hz = Number(element('labHz').value);
    const selected = element('labTransport').value;
    if (selected === 'Direct UDP ATAG v3' && !config.speed && !config.brightness && !config.color)
      throw RangeError('Включите Speed, Brightness или RGB для Direct UDP.');
    const simulation = { delayMs: element('labDelay').valueAsNumber, dropCommandEvery: element('labDrop').valueAsNumber,
      dropResponseEvery: element('labLost').valueAsNumber,
      duplicateEvery: element('labDuplicate').valueAsNumber, reorderEvery: element('labReorder').valueAsNumber };
    if (Object.values(simulation).some(value => !Number.isSafeInteger(value) || value < 0))
      throw RangeError('Проверьте параметры транспорта.');
    const file = element('labWav').files[0];
    let pcm;
    let playbackStart = null;
    if (file) {
      const context = new AudioContext({ sampleRate: RATE });
      audioContext = context;
      await context.resume();
      const buffer = await wavData(file, context);
      if (token !== generation) return;
      pcm = buffer.getChannelData(0);
      source = context.createBufferSource();
      source.buffer = buffer;
      source.connect(context.destination);
      playbackStart = context.currentTime;
      source.start(playbackStart);
    } else {
      pcm = asFloat(syntheticPcm(element('labScenario').value));
    }
    const analyzer = new AudioAnalyzer();
    const music = new MusicAnalysis();
    const compareDirect = selected === 'Direct UDP ATAG v3';
    const direct = new AudioModulator(compareDirect ? {
      mask: (config.speed ? MOD_SPEED : 0) | (config.brightness ? MOD_BRIGHTNESS : 0) |
        (config.color ? MOD_COLOR : 0),
      minSpeed: config.fixedSpeed ?? config.minSpeed, maxSpeed: config.fixedSpeed ?? config.maxSpeed,
      minBrightness: config.minBrightness, maxBrightness: config.maxBrightness,
      sensitivity: config.sensitivity, silenceDbfs: config.silenceDbfs,
      attackMs: config.attackMs, releaseMs: config.releaseMs,
      speedMs: config.smoothingMs, colorMs: config.colorDurationMs
    } : {});
    function createRun(name) {
      const controller = new ModulationController(config, hz);
      const run = { name, controller, applied: 0, latency: 0, history: [], accents: [], journal: [], now: 0, silent: true };
      const log = (kind, packet, time) => {
        if (kind === 'applied' && packet.event?.channel === 'speed') {
          run.applied++;
          run.latency += time - packet.event.timeMs;
        }
        run.journal.unshift(Math.round(time) + ' мс ' + kind + ' #' + (packet.id ?? packet.body?.sequence ?? ''));
        if (run.journal.length > 100) run.journal.pop();
      };
      const model = new GeneratorModel(base);
      run.transport = new SimulatedTransport(controller, model, log);
      controller.start(0, base);
      return run;
    }
    const run = createRun(compareDirect ? "HTTP" : selected);
    if (compareDirect) run.direct = new DirectLab(hz, config.pcmTimeoutMs, base, simulation, direct.settings.mask);
    const { controller, transport } = run;
    current = run;
    const start = performance.now();
    const context = audioContext;
    let sequence = 0;
    let next = 20;
    let legacy;
    function frame(wall) {
      if (token !== generation) return;
      const elapsed = context ? (context.currentTime - playbackStart) * 1000 : wall - start;
      const active = () => run.direct ? run.direct.cadence.running : !transport.closed;
      while (next <= elapsed && active()) {
        const position = sequence * SAMPLES;
        if (position < pcm.length) {
          run.direct?.cadence.pcm(next);
          controller.pcm(next);
          analyzer.accept({ session: 'lab', state: 'running', sequence, position,
            samples: pcm.subarray(position, position + SAMPLES) }, (result, end) => {
            const timeMs = Number(end) * 1000 / RATE;
            const analysis = music.update(result, timeMs, config);
            if (!run.direct) {
              controller.ingest(analysis, next);
            }
            run.silent = analysis.silent;
            if (analysis.accentStrength) run.accents.push(timeMs);
            legacy = direct.update(result, { session: 'lab', timeMs });
            run.direct?.update(legacy);
          });
          sequence++;
        }
        if (position >= pcm.length) run.direct?.cadence.stop();
        run.direct?.tick(next);
        if (!run.direct) {
          transport.tick(next, simulation);
        }
        run.history.push([next, run.direct?.udp.sample ?? transport.sample(), run.direct?.http.sample ?? legacy]);
        if (run.history.length > 301) run.history.shift();
        while (run.accents[0] < next - 6000) run.accents.shift();
        run.now = next;
        next += 20;
      }
      render(run);
      if (active()) requestAnimationFrame(frame);
      else {
        closeAudio();
        element('labRun').disabled = false;
        element('labStop').disabled = true;
      }
    }
    requestAnimationFrame(frame);
  } catch (error) {
    if (token === generation) {
      stop();
      element('labStatus').textContent = error.message;
    }
  }
};
