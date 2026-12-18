import { FRAME, decode, SOURCES } from './audio_protocol.mjs';

export const APPASSETS_ENDPOINT = '/audio/v1/frames';
const HTTP_STATES = ['STOPPED', 'STARTING', 'RUNNING', 'STOPPING', 'ERROR'];
const MAX_FRAMES = 4;

async function readBatch(response) {
  if (response.status !== 200) {
    await response.body?.cancel();
    throw Error('Audio HTTP ' + response.status);
  }
  const header = name => response.headers.get('X-Audio-' + name);
  const decimal = name => {
    const raw = header(name);
    const value = Number(raw);
    if (!/^\d+$/.test(raw ?? '') || !Number.isSafeInteger(value)) throw Error('Invalid X-Audio-' + name);
    return value;
  };
  if (header('Version') !== '1') throw Error('Unsupported HTTP audio version');
  const state = header('State');
  const session = header('Session');
  const sourceId = header('Source');
  const source = /^[0-2]$/.test(sourceId ?? '') ? SOURCES[Number(sourceId)] : null;
  const revision = decimal('Revision');
  const captureLoss = header('Capture-Loss');
  if (revision < 1 || !HTTP_STATES.includes(state) ||
      !(session && /^[0-9a-f]{32}$/.test(session) && source ||
        session === '' && sourceId === 'none' && state === 'STOPPED') ||
      captureLoss !== (source && source !== 'test' ? 'unknown' : 'none')) {
    throw Error('Invalid HTTP audio metadata');
  }
  const dropped = decimal('Dropped'), delivered = decimal('Delivered');
  const detail = header('Detail') ?? '';
  const contentType = response.headers.get('Content-Type')?.split(';')[0].trim();
  if (contentType !== 'application/octet-stream') throw Error('Invalid HTTP audio content type');

  const reader = response.body?.getReader();
  const bytes = new Uint8Array(MAX_FRAMES * FRAME);
  let length = 0;
  if (reader) {
    try {
      while (true) {
        const { done, value } = await reader.read();
        if (done) break;
        if (length + value.length > bytes.length) throw Error('Invalid HTTP audio response size');
        bytes.set(value, length);
        length += value.length;
      }
    } catch (error) {
      await reader.cancel().catch(() => {});
      throw error;
    } finally {
      reader.releaseLock();
    }
  }
  if (length % FRAME || (length && state !== 'RUNNING')) throw Error('Invalid HTTP audio response size');
  const blocks = [];
  for (let offset = 0; offset < length; offset += FRAME) {
    const block = decode(bytes.buffer.slice(offset, offset + FRAME));
    if (block.session !== session || block.source !== source || block.state !== 'running' ||
        (blocks.length && blocks.at(-1).sequence >= block.sequence)) throw Error('Mixed or out-of-order HTTP audio batch');
    blocks.push(block);
  }
  return { state, session, source, revision, captureLoss, dropped, delivered, detail, blocks, length };
}

export function appassetsTransport({ token, fetcher = globalThis.fetch, timeout = 1500 }, handlers) {
  if (!token) throw Error('Missing appassets audio token');
  let active = true;
  let controller, delay;
  async function poll() {
    const started = performance.now();
    controller = new AbortController();
    const deadline = setTimeout(() => controller.abort(), timeout);
    handlers.request();
    let interval = 100;
    try {
      const response = await fetcher(APPASSETS_ENDPOINT, {
        headers: { 'X-Audio-Token': token }, cache: 'no-store', redirect: 'error', signal: controller.signal
      });
      if (!active || controller.signal.aborted) {
        await response.body?.cancel();
        return;
      }
      const batch = await readBatch(response);
      if (active && !controller.signal.aborted) {
        handlers.open();
        handlers.batch({ ...batch, duration: performance.now() - started });
        interval = batch.blocks.length ? 20 : batch.state === 'RUNNING' ? 40 : 100;
      }
    } catch (error) {
      if (active && !controller.signal.aborted) handlers.error(error.message);
    } finally {
      const expired = controller.signal.aborted;
      clearTimeout(deadline);
      controller.abort();
      if (active) {
        if (expired) handlers.error('HTTP audio request timed out');
        delay = setTimeout(poll, interval);
      }
    }
  }
  void poll();
  return () => {
    active = false;
    clearTimeout(delay);
    controller.abort();
  };
}

