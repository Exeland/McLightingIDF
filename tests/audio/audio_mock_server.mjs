import { createServer } from 'node:http';
import { createHash, randomBytes } from 'node:crypto';
import { readFile } from 'node:fs/promises';
import { FRAME, HEADER, RATE, SAMPLES } from './audio_protocol.mjs';

export function makeFrame(session, sequence, tones, flags = 0) {
  const frame = Buffer.alloc(FRAME);
  frame.write('MCAU');
  frame[4] = 1;
  frame[7] = flags;
  session.copy(frame, 8);
  frame.writeUInt32LE(sequence, 24);
  frame.writeBigUInt64LE(BigInt(sequence) * BigInt(SAMPLES), 28);
  frame.writeUInt16LE(RATE, 36);
  frame[38] = frame[39] = 1;
  for (let i = 0; i < SAMPLES; i++) {
    const time = (sequence * SAMPLES + i) / RATE;
    const value = tones.reduce((sum, [hz, amplitude]) =>
      sum + amplitude * Math.sin(2 * Math.PI * hz * time), 0);
    frame.writeInt16LE(Math.max(-32768, Math.min(32767, Math.round(value * 32768))), HEADER + 2 * i);
  }
  return frame;
}

const files = new Map([
  ['/audio_test.html', 'text/html'], ['/audio_test.css', 'text/css'],
  ...['test', 'receiver', 'protocol', 'analyzer', 'modulator', 'websocket', 'appassets',
    'local_lab', 'local_controller', 'music_analysis', 'generator_model', 'scenarios']
    .map(name => ['/audio_' + name + '.mjs', 'text/javascript'])
]);

export function createMockServer() {
  const token = randomBytes(24).toString('hex');
  const origin = () => 'http://127.0.0.1:' + server.address().port;
  const validHost = req => 'http://' + req.headers.host === origin();
  const server = createServer(async (req, res) => {
    res.setHeader('Cache-Control', 'no-store');
    const path = req.url === '/' ? '/audio_test.html' : req.url;
    if (!validHost(req) || req.method !== 'GET') return res.writeHead(403).end();
    if (path === '/config') return res.writeHead(200, { 'Content-Type': 'application/json' }).end(JSON.stringify({ token }));
    if (!files.has(path)) return res.writeHead(404).end();
    try {
      const file = await readFile(new URL('.' + path, import.meta.url));
      res.writeHead(200, { 'Content-Type': files.get(path) + '; charset=utf-8' }).end(file);
    } catch {
      res.writeHead(500).end();
    }
  });

  server.on('upgrade', (req, socket, head) => {
    const url = new URL(req.url, origin());
    const key = req.headers['sec-websocket-key'];
    if (!validHost(req) || req.headers.origin !== origin() || url.pathname !== '/pcm' ||
        url.searchParams.get('token') !== token || req.method !== 'GET' ||
        req.headers.upgrade?.toLowerCase() !== 'websocket' ||
        req.headers['sec-websocket-version'] !== '13' ||
        !/^[A-Za-z0-9+/]{22}==$/.test(key ?? '') || head.length) {
      socket.end('HTTP/1.1 403 Forbidden\r\nConnection: close\r\n\r\n');
      return;
    }
    const toneText = url.searchParams.get('tones') ?? '1000:0.5';
    const tones = toneText ? toneText.split(',').map(tone => tone.split(':').map(Number)) : [];
    if (tones.length > 8 || tones.some(t => t.length !== 2 ||
      !(t[0] > 0 && t[0] < RATE / 2 && t[1] >= 0 && t[1] <= 1))) {
      socket.end('HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n');
      return;
    }
    const accept = createHash('sha1').update(key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').digest('base64');
    socket.setNoDelay(true);
    socket.write('HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ' + accept + '\r\n\r\n');
    const fault = url.searchParams.get('fault');
    let session = randomBytes(16), sequence = 0, tick = 0, discontinuity = false;
    const timer = setInterval(() => {
      tick++;
      if (tick === 25 && fault === 'disconnect') return socket.destroy();
      if ((tick === 25 && fault === 'session') || sequence > 0xffffffff) {
        session = randomBytes(16);
        sequence = 0;
      }
      const current = sequence++;
      if (socket.writableLength || (tick === 25 && fault === 'gap')) {
        discontinuity = true;
        return;
      }
      let payload = makeFrame(session, current, tones, Number(discontinuity));
      discontinuity = false;
      if (tick === 25 && fault === 'size') payload = payload.subarray(0, -1);
      if (tick === 25 && fault === 'version') payload[4] = 2;
      if (tick === 25 && fault === 'duplicate') payload = makeFrame(session, current - 1, tones);
      if (tick === 25 && fault === 'reorder') payload = makeFrame(session, current - 2, tones);
      const envelope = Buffer.from([0x82, 126, payload.length >> 8, payload.length & 255]);
      socket.write(Buffer.concat([envelope, payload]));
    }, 20);
    socket.on('close', () => clearInterval(timer));
    socket.on('error', () => socket.destroy());
    // The test endpoint accepts no application data. Any client frame ends the connection.
    socket.on('data', () => socket.end(Buffer.from([0x88, 0x00])));
  });
  return server;
}

if (import.meta.main) {
  createMockServer().listen(Number(process.argv[2] ?? 8765), '127.0.0.1', function () {
    console.log('http://127.0.0.1:' + this.address().port + '/audio_test.html');
  });
}


