import { appassetsTransport } from './audio_appassets.mjs';
import { AudioReceiver } from './audio_receiver.mjs';
import { AudioAnalyzer, HOP } from './audio_analyzer.mjs';
import { AudioModulator, MOD_SPEED, MOD_BRIGHTNESS, MOD_COLOR } from './audio_modulator.mjs';
import { RATE, SAMPLES } from './audio_protocol.mjs';

const receiver = new AudioReceiver();
const analyzer = new AudioAnalyzer();
const modulator = new AudioModulator();
const element = id => document.getElementById(id);
let preview = null;
function resetAnalysis() {
  analyzer.reset();
  modulator.reset();
  preview = null;
}

element('modulation').oninput = () => {
  const mask = (element('modSpeed').checked ? MOD_SPEED : 0) |
    (element('modBrightness').checked ? MOD_BRIGHTNESS : 0) |
    (element('modColor').checked ? MOD_COLOR : 0);
  const value = id => element(id).valueAsNumber;
  const smooth = value('modSmooth');
  try {
    modulator.configure({
      mask, sensitivity: value('modSensitivity'), attackMs: smooth * 0.175,
      releaseMs: smooth, speedMs: smooth * 0.6, colorMs: smooth * 0.75,
      minBrightness: value('modMinBrightness'), maxBrightness: value('modMaxBrightness'),
      minSpeed: value('modMinSpeed'), maxSpeed: value('modMaxSpeed')
    });
    element('modError').textContent = '';
  } catch {
    element('modError').textContent = 'Проверьте диапазоны модуляции.';
  }
};
let attempt = 0;
let revision = receiver.revision;
let appassetsToken = '';
window.startAudioMonitor = token => {
  appassetsToken = token;
  element('transport').value = 'android';
  document.querySelector('form').requestSubmit();
};
let bytes = 0, speed = 0, lastTime = performance.now();

document.querySelector('form').onsubmit = async event => {
  event.preventDefault();
  const current = ++attempt;
  receiver.stop();
  receiver.reset();
  resetAnalysis();
  bytes = speed = 0;
  lastTime = performance.now();
  try {
    if (element('transport').value === 'android') {
      receiver.connect({ token: appassetsToken }, appassetsTransport);
      return;
    }
    let url = element('address').value.trim();
    if (!url) {
      const response = await fetch('/config');
      if (!response.ok) throw Error('Конфигурация имитатора недоступна');
      const { token } = await response.json();
      const query = new URLSearchParams({ token, tones: element('tones').value, fault: element('fault').value });
      url = 'ws://' + location.host + '/pcm?' + query;
    }
    if (current === attempt) receiver.connect(url);
  } catch (error) {
    if (current === attempt) receiver.error = error.message;
  }
};

element('stop').onclick = () => {
  attempt++;
  receiver.stop();
  resetAnalysis();
};
window.addEventListener('pagehide', element('stop').onclick);

function draw(id, values, min, max) {
  const canvas = element(id);
  const ctx = canvas.getContext('2d');
  ctx.clearRect(0, 0, canvas.width, canvas.height);
  if (!values) return;
  ctx.beginPath();
  ctx.strokeStyle = '#175e87';
  for (let i = 0; i < values.length; i++) {
    const x = i * (canvas.width - 1) / (values.length - 1);
    const y = (max - Math.max(min, Math.min(max, values[i]))) / (max - min) * (canvas.height - 1);
    if (i === 0) ctx.moveTo(x, y);
    else ctx.lineTo(x, y);
  }
  ctx.stroke();
}

const db = value => value == null ? '—' : value === -Infinity ? '−∞' : value.toFixed(2);
function update(now) {
  const fill = receiver.bufferedSamples;
  if (receiver.status === 'disconnected' || receiver.revision !== revision) resetAnalysis();
  revision = receiver.revision;
  receiver.drain(block => {
    const previous = analyzer.result;
    analyzer.accept(block);
    if (!analyzer.result) {
      modulator.reset();
      preview = null;
    } else if (analyzer.result !== previous) {
      const end = Number(block.position) + block.samples.length - (analyzer.length - HOP);
      preview = modulator.update(analyzer.result, { session: block.session, timeMs: end * 1000 / RATE });
    }
  });
  const { latest, stats, status } = receiver;
  const { http } = receiver;
  const fresh = receiver.lastArrival !== null && now - receiver.lastArrival < 250;
  if (!fresh && receiver.lastArrival !== null) resetAnalysis();
  const result = fresh ? analyzer.result : null;
  if (now - lastTime >= 1000) {
    speed = Math.round((stats.bytes - bytes) * 1000 / (now - lastTime));
    bytes = stats.bytes;
    lastTime = now;
  }
  element('stats').textContent = [
    'Соединение · ' + status,
    latest ? 'v1 · PCM s16le · ' + RATE + ' Гц · mono · 20 мс · ' + latest.source + ' · ' + (http?.state ?? latest.state) : '',
    'Сеанс · ' + ((http?.session ?? latest?.session) || '—') + ' · сеансов ' + stats.sessions,
    http ? 'Android · ' + http.state + ' · ' + (http.source ?? '—') + ' · потери захвата ' + http.captureLoss + ' · ' + http.detail : '',
    http ? 'HTTP · запросов ' + stats.requests + ' · кадров в последнем ответе ' + http.count +
      ' · ' + http.duration.toFixed(1) + ' мс · отброшено Android ' + http.dropped +
      ' · выдано Android ' + http.delivered : 'HTTP · запросов ' + stats.requests,
    'Интервал поступления · ' + (receiver.frameInterval?.toFixed(1) ?? '—') + ' мс',
    http?.state === 'RUNNING' && http.count === 0 ? 'Последний ответ без новых кадров' : '',
    http?.state === 'RUNNING' && !fresh ? 'Ожидание PCM' : '',
    'Блоки · ' + stats.received + ' получено / ' + stats.missing + ' пропущено / ' +
      stats.rejected + ' отклонено / ' + stats.dropped + ' удалено из очереди',
    'Скорость · ' + speed + ' байт/с с заголовками',
    'Буфер · ' + fill + ' / ' + receiver.capacity * SAMPLES + ' отсчётов',
    'RMS · ' + db(result?.rmsDbfs) + ' dBFS   Peak · ' + db(result?.peakDbfs) + ' dBFS',
    'Доминирующая частота · ' + (result?.dominantHz?.toFixed(2) ?? '—') + ' Гц'
  ].filter(Boolean).join('\n');
  element('error').textContent = receiver.error;
  const sample = fresh && preview?.fresh ? modulator.snapshot() : null;
  const rgb = sample && (sample.mask & MOD_COLOR) ? [sample.r, sample.g, sample.b].join(', ') : '';
  element('modOutput').textContent = [
    'Яркость ' + (sample && (sample.mask & MOD_BRIGHTNESS) ? sample.brightness : '—'),
    'Скорость ' + (sample && (sample.mask & MOD_SPEED) ? sample.speed : '—'),
    'RGB ' + (rgb || '—')
  ].join(' · ');
  element('modSwatch').style.backgroundColor = rgb ? 'rgb(' + rgb + ')' : '';
  draw('wave', result?.signal, -1, 1);
  draw('spectrum', result?.spectrum, -100, 0);
  requestAnimationFrame(update);
}
requestAnimationFrame(update);



