import { decode, SAMPLES } from './audio_protocol.mjs';

import { websocketTransport } from './audio_websocket.mjs';

export class AudioReceiver {
  constructor({ transport = websocketTransport, capacity = 8 } = {}) {
    if (!Number.isSafeInteger(capacity) || capacity < 1) throw RangeError('Invalid capacity');
    this.transport = transport;
    this.capacity = capacity;
    this.reset();
  }

  reset() {
    this.queue = [];
    this.latest = null;
    this.http = null;
    this.lastArrival = null;
    this.frameInterval = null;
    this.revision = (this.revision ?? 0) + 1;
    this.stats = { received: 0, missing: 0, dropped: 0, bytes: 0, rejected: 0, requests: 0, sessions: 0 };
    this.error = '';
    this.status = 'disconnected';
  }

  connect(url, transport = this.transport) {
    this.stop();
    this.reset();
    this.status = 'connecting';
    const generation = this.generation;
    const active = callback => value => {
      if (this.generation === generation) callback(value);
    };
    try {
      this.release = transport(url, {
        open: active(() => { this.status = 'connected'; }),
        close: active(() => { this.stop(); }),
        error: active(message => {
          this.error = message;
          if (transport !== websocketTransport) this.clearAudio();
        }),
        request: active(() => { this.stats.requests++; }),
        batch: active(batch => this.acceptBatch(batch)),
        frame: active(buffer => this.accept(buffer))
      });
    } catch (error) {
      this.error = error.message;
      this.stop();
    }
  }

  stop() {
    this.generation = (this.generation ?? 0) + 1;
    this.release?.();
    this.release = null;
    this.status = 'disconnected';
    this.queue.length = 0;
  }

  clearAudio() {
    this.stats.dropped += this.queue.length;
    this.queue.length = 0;
    this.revision++;
    this.lastArrival = this.frameInterval = null;
  }

  acceptBatch(batch) {
    this.stats.bytes += batch.length;
    const previous = this.http;
    if ((previous && batch.revision <= previous.revision) || (!batch.session && previous?.session) ||
        (previous?.session === batch.session &&
         (batch.delivered < previous.delivered || batch.dropped < previous.dropped ||
          batch.source !== previous.source ||
          (batch.blocks.length && this.latest && batch.blocks[0].sequence <= this.latest.sequence)))) {
      this.reject('Stale HTTP audio batch');
      return;
    }
    if (batch.session !== previous?.session) {
      if (batch.session) this.stats.sessions++;
      this.stats.missing = 0;
      this.clearAudio();
      this.latest = null;
    }
    if (batch.state !== 'RUNNING') this.clearAudio();
    this.http = { ...batch, count: batch.blocks.length };
    delete this.http.blocks;
    this.error = '';
    for (const block of batch.blocks) this.acceptBlock(block);
    if (batch.blocks.length) this.recordArrival();
  }

  recordArrival() {
    const now = performance.now();
    this.frameInterval = this.lastArrival === null ? null : now - this.lastArrival;
    this.lastArrival = now;
  }

  reject(message) {
    this.stats.rejected++;
    this.error = message;
  }

  accept(buffer) {
    this.stats.bytes += buffer?.byteLength ?? 0;
    try {
      this.acceptBlock(decode(buffer));
      this.recordArrival();
    } catch (error) {
      this.reject(error.message);
    }
  }

  acceptBlock(block) {
    const previous = this.latest;
    if (previous?.session === block.session) {
      if (previous.source !== block.source || previous.state === 'ended' ||
          block.sequence <= previous.sequence) throw Error('Invalid stream sequence');
      const gap = block.sequence - previous.sequence - 1;
      this.stats.missing += gap;
      if (gap || block.discontinuity || block.state !== 'running') this.clearAudio();
    } else {
      this.clearAudio();
      if (!this.http) {
        this.stats.sessions++;
        this.stats.missing = 0;
      }
      this.stats.missing += block.sequence;
    }
    this.latest = block;
    this.stats.received++;
    if (block.state !== 'running') return;
    if (this.queue.length === this.capacity) {
      this.queue.shift();
      this.stats.dropped++;
      this.revision++;
    }
    this.queue.push(block);
  }

  drain(consume) {
    for (const block of this.queue.splice(0)) consume(block);
  }

  get bufferedSamples() {
    return this.queue.length * SAMPLES;
  }
}



