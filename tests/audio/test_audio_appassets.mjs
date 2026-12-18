import { readFile } from 'node:fs/promises';
import { makeFrame } from './audio_mock_server.mjs';
import assert from 'node:assert/strict';
import test from 'node:test';
import { setTimeout as sleep } from 'node:timers/promises';
import { AudioAnalyzer } from './audio_analyzer.mjs';
import { appassetsTransport } from './audio_appassets.mjs';
import { FRAME, decode } from './audio_protocol.mjs';
import { AudioReceiver } from './audio_receiver.mjs';

const first = '000102030405060708090a0b0c0d0e0f';
const second = '101112131415161718191a1b1c1d1e1f';

function androidFrame(sequence, session = first) {
  const data = makeFrame(Buffer.from(session, 'hex'), sequence, []);
  for (let i = 40; i < data.length; i += 2) data.writeInt16LE(-1234, i);
  return data;
}

let nextRevision = 0;
function reply(sequences = [], { session = first, state = 'RUNNING', dropped = 0,
    delivered = 4, revision = ++nextRevision, body = Buffer.concat(sequences.map(sequence => androidFrame(sequence, session))) } = {}) {
  return new Response(body, { headers: {
    'Content-Type': 'application/octet-stream',
    'X-Audio-Version': '1', 'X-Audio-State': state, 'X-Audio-Session': session,
    'X-Audio-Source': '0', 'X-Audio-Revision': String(revision), 'X-Audio-Capture-Loss': 'none', 'X-Audio-Dropped': String(dropped), 'X-Audio-Delivered': String(delivered)
  } });
}

async function until(predicate) {
  const deadline = performance.now() + 2000;
  while (!predicate()) {
    assert.ok(performance.now() < deadline, 'Timed out waiting for poll');
    await sleep(5);
  }
}

function connect(t, fetcher, options = {}) {
  const receiver = new AudioReceiver(options);
  t.after(() => receiver.stop());
  receiver.connect({ token: 'debug', fetcher, timeout: options.timeout }, appassetsTransport);
  return receiver;
}

test('Android reference frame and four-frame reference response', async t => {
  const frame = decode(Uint8Array.from(androidFrame(3)).buffer);
  assert.equal(frame.position, 2880n);
  assert.equal(frame.samples[0], -1234 / 32768);
  const receiver = connect(t, async (path, request) => {
    assert.equal(path, '/audio/v1/frames');
    assert.equal(request.headers['X-Audio-Token'], 'debug');
    return reply([3, 4, 5, 6], { dropped: 3 });
  }, { capacity: 3 });
  await until(() => receiver.http?.count === 4);
  assert.equal(receiver.bufferedSamples, 2880);
  assert.equal(receiver.http.dropped, 3);
  assert.equal(receiver.stats.dropped, 1);
});

test('one frame, empty RUNNING, STOPPED and ERROR', async t => {
  const responses = [
    reply([0]), reply(), reply([], { state: 'STOPPED' }), reply([], { state: 'ERROR' })
  ];
  const receiver = connect(t, async () => responses.shift() ?? reply([], { state: 'ERROR' }));
  await until(() => receiver.http?.count === 1);
  assert.equal(receiver.bufferedSamples, 960);
  await until(() => receiver.http?.state === 'RUNNING' && receiver.http.count === 0);
  assert.equal(receiver.stats.received, 1);
  await until(() => receiver.http?.state === 'STOPPED');
  assert.equal(receiver.bufferedSamples, 0);
  await until(() => receiver.http?.state === 'ERROR');
  assert.equal(receiver.bufferedSamples, 0);
});

for (const [label, body] of [
  ['partial', androidFrame(0).subarray(1)],
  ['oversized', Buffer.alloc(FRAME * 5)],
  ['mixed session', Buffer.concat([androidFrame(0), androidFrame(0, second)])],
  ['wrong magic', Buffer.alloc(FRAME)]
]) {
  test('rejects ' + label + ' response atomically', async t => {
    const receiver = connect(t, async () => reply([], { body }));
    await until(() => receiver.error);
    assert.equal(receiver.stats.received, 0);
    assert.equal(receiver.bufferedSamples, 0);
  });
}

test('gap resets FFT and queued PCM, new session rejects retired batches', async t => {
  const responses = [
    reply([0, 1, 2]), reply([4]), reply([0], { session: second, delivered: 1 }),
    reply([5], { revision: 1 })
  ];
  const receiver = connect(t, async () => responses.shift() ?? reply([], { session: second, delivered: 1 }));
  const analyzer = new AudioAnalyzer();
  await until(() => receiver.stats.received === 3);
  receiver.drain(block => analyzer.accept(block));
  assert.ok(analyzer.result);
  await until(() => receiver.stats.missing === 1);
  receiver.drain(block => analyzer.accept(block));
  assert.equal(analyzer.result, null);
  await until(() => receiver.http.session === second);
  assert.equal(receiver.stats.sessions, 2);
  assert.equal(receiver.bufferedSamples, 960);
  await until(() => receiver.error === 'Stale HTTP audio batch');
  assert.equal(receiver.latest.session, second);
});

test('deadline, cancellation, serialization and late responses', async t => {
  let total = 0, concurrent = 0, maximum = 0, aborted = 0;
  const receiver = connect(t, (_, { signal }) => new Promise(resolve => {
    maximum = Math.max(maximum, ++concurrent);
    total++;
    signal.addEventListener('abort', () => {
      aborted++;
      concurrent--;
      resolve(reply([0]));
    }, { once: true });
  }), { timeout: 25 });
  await until(() => receiver.error === 'HTTP audio request timed out');
  await until(() => total === 2);
  receiver.stop();
  await sleep(130);
  assert.equal(total, 2);
  assert.equal(maximum, 1);
  assert.equal(aborted, 2);
  assert.equal(receiver.stats.received, 0);
});

test('stopped generation ignores response delivered after reconnect', async t => {
  let complete;
  const receiver = connect(t, () => new Promise(resolve => { complete = resolve; }));
  receiver.connect({ token: 'new', fetcher: async () => reply([0], { session: second }) }, appassetsTransport);
  complete(reply([0]));
  await until(() => receiver.latest);
  assert.equal(receiver.latest.session, second);
  assert.equal(receiver.stats.received, 1);
});


test('shared Android/Kotlin MCAU fixture sequence and HTTP headers', async t => {
  const fixture = name => readFile(new URL('fixtures/' + name, import.meta.url));
  const rows = (await fixture('manifest.tsv')).toString().trim().split(/\r?\n/).slice(1);
  let deliver;
  const receiver = connect(t, () => new Promise(resolve => { deliver = resolve; }));
  for (const row of rows) {
    const [name, revision, state, session, source, dropped, delivered, detail, captureLoss, accepted, gaps, expected] = row.split('\t');
    const data = await fixture(name + '.bin');
    const described = [];
    for (let offset = 0; offset < data.length; offset += FRAME) {
      const block = decode(Uint8Array.from(data.subarray(offset, offset + FRAME)).buffer);
      described.push([block.sequence, block.position, Number(block.discontinuity)].join(':'));
    }
    assert.equal(described.join(',') || '-', expected, name);
    await until(() => deliver);
    const resolve = deliver;
    deliver = null;
    resolve(new Response(data, { headers: {
      'Content-Type': 'application/octet-stream',
      'X-Audio-Version': '1', 'X-Audio-Revision': revision, 'X-Audio-State': state,
      'X-Audio-Session': session === '-' ? '' : session, 'X-Audio-Source': source,
      'X-Audio-Dropped': dropped, 'X-Audio-Delivered': delivered,
      'X-Audio-Detail': detail === '-' ? '' : detail, 'X-Audio-Capture-Loss': captureLoss
    } }));
    if (accepted === 'true') {
      await until(() => receiver.http?.revision === Number(revision));
      assert.equal(receiver.http.count, described.length, name);
      assert.equal(receiver.stats.missing, Number(gaps), name);
    } else {
      await until(() => receiver.error === 'Stale HTTP audio batch');
      assert.ok(receiver.http.revision > Number(revision));
    }
  }
  assert.equal(receiver.http.state, 'ERROR');
  assert.equal(receiver.bufferedSamples, 0);
});
