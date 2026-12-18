import test from 'node:test';
import assert from 'node:assert/strict';
import { AudioReceiver } from './audio_receiver.mjs';
import { decode } from './audio_protocol.mjs';
import { createMockServer, makeFrame } from './audio_mock_server.mjs';

const frame = (sequence, session = 1) => makeFrame(Buffer.alloc(16, session), sequence, []);
const buffer = data => Uint8Array.from(data).buffer;
test('PCM decoding and protocol validation', () => {
  const pcm = frame(3);
  pcm.writeInt16LE(-32768, 40);
  pcm.writeInt16LE(-1, 42);
  pcm.writeInt16LE(32767, 44);
  const decoded = decode(buffer(pcm));
  assert.deepEqual([...decoded.samples.slice(0, 3)], [-1, -1 / 32768, 32767 / 32768]);
  assert.equal(decoded.position, 2880n);
  assert.throws(() => decode(buffer(pcm.subarray(1))), /size/);
  pcm[4] = 2;
  assert.throws(() => decode(buffer(pcm)), /version/);
  pcm[4] = 1;
  pcm[39] = 2;
  assert.throws(() => decode(buffer(pcm)), /metadata/);
});

test('gap, duplicate, reorder, buffer limit, new session and sustained input', () => {
  const receiver = new AudioReceiver({ capacity: 3 });
  for (const sequence of [0, 2, 2, 1, 3]) receiver.accept(buffer(frame(sequence)));
  assert.equal(receiver.stats.missing, 1);
  assert.equal(receiver.stats.rejected, 2);
  assert.equal(receiver.latest.sequence, 3);
  receiver.accept(buffer(frame(0, 2)));
  assert.equal(receiver.queue.length, 1);
  for (let i = 1; i <= 30_000; i++) receiver.accept(buffer(frame(i, 2)));
  assert.equal(receiver.bufferedSamples, 2880);
  assert.equal(receiver.stats.received, 30_004);
  assert.equal(receiver.stats.dropped, 30_001);
  const drained = [];
  receiver.drain(block => drained.push(block.sequence));
  assert.deepEqual(drained, [29_998, 29_999, 30_000]);
});

test('disconnect, reconnect, stop and callbacks from replaced transport', () => {
  let handlers, releases = 0;
  const receiver = new AudioReceiver({ transport: (_, next) => {
    handlers = next;
    return () => { releases++; };
  } });
  receiver.connect('first');
  handlers.open();
  handlers.frame(buffer(frame(0)));
  const old = handlers;
  handlers.close();
  assert.equal(receiver.status, 'disconnected');
  assert.equal(receiver.bufferedSamples, 0);
  receiver.connect('next');
  handlers.open();
  old.close();
  old.frame(buffer(frame(1)));
  assert.equal(receiver.status, 'connected');
  assert.equal(receiver.stats.received, 0);
  handlers.frame(buffer(frame(0, 2)));
  assert.equal(receiver.latest.session, '02'.repeat(16));
  receiver.stop();
  assert.equal(releases, 2);
});

test('loopback HTTP and binary WebSocket, origin/token checks and mock gap', async t => {
  const server = createMockServer();
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(0, '127.0.0.1', resolve);
  });
  t.after(() => server.close());
  const host = '127.0.0.1:' + server.address().port;
  const origin = 'http://' + host;
  const page = await fetch(origin);
  assert.equal(page.status, 200);
  assert.match(await page.text(), /audio_test.mjs/);
  const { token } = await (await fetch(origin + '/config')).json();
  for (const [provided, allowedOrigin] of [['wrong', origin], [token, 'https://example.test']]) {
    const rejected = new WebSocket('ws://' + host + '/pcm?token=' + provided, { headers: { Origin: allowedOrigin } });
    assert.equal((await new Promise(resolve => {
      rejected.onerror = () => resolve('rejected');
      rejected.onopen = () => { rejected.close(); resolve('accepted'); };
    })), 'rejected');
  }
  const socket = new WebSocket('ws://' + host + '/pcm?token=' + token + '&fault=gap', { headers: { Origin: origin } });
  t.after(() => socket.close());
  socket.binaryType = 'arraybuffer';
  const receiver = new AudioReceiver();
  await new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(Error('Mock stream timed out')), 3000);
    socket.onerror = () => { clearTimeout(timer); reject(Error('Mock handshake failed')); };
    socket.onmessage = event => {
      receiver.accept(event.data);
      if (receiver.stats.missing === 1) {
        clearTimeout(timer);
        resolve();
      }
    };
  });
  assert.equal(receiver.latest.sequence, 25);
  assert.equal(receiver.latest.discontinuity, true);
});
