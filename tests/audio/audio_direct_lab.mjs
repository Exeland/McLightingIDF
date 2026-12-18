import { encodeAtagV3 } from './audio_direct_atag.mjs';
import { DirectCadence, directSnapshot } from './audio_direct_stream.mjs';

// Browser-only comparison. The socket and the HTTP link are modeled locally.
export class DirectLab {
  constructor(hz, timeout, base, network, mask = 7) {
    if (!Number.isInteger(mask) || mask < 1 || mask > 7) throw new RangeError('Direct session mask');
    this.cadence = new DirectCadence(hz, timeout);
    this.cadence.start();
    this.base = base;
    this.network = network;
    this.mask = mask;
    this.streamId = new Uint8Array(16);
    this.udp = { sent: 0, accepted: 0, bytes: 0, sequence: 0, sample: base, pending: [] };
    this.http = { sent: 0, accepted: 0, bytes: 0, sample: base, ready: 0 };
  }

  update(result) {
    if (result.fresh) this.cadence.update(directSnapshot(result, this.mask));
  }

  tick(now) {
    const { udp, http, network } = this;
    const every = (value, count) => value > 0 && count % value === 0;
    const receiveHttp = () => {
      if (http.pending?.receiveAt <= now) {
        http.sample = http.pending.snapshot;
        http.accepted++;
        http.pending = null;
      }
    };
    receiveHttp();
    this.cadence.tick(now, snapshot => {
      const sequence = ++udp.sent;
      const packet = encodeAtagV3(this.streamId, sequence, snapshot, this.mask);
      udp.bytes += packet.length;
      const receiveAt = now + network.delayMs +
        (every(network.reorderEvery, sequence) ? 2 * this.cadence.interval : 0);
      if (!every(network.dropCommandEvery, sequence)) {
        const delivery = { receiveAt, sequence, snapshot };
        udp.pending.push(delivery);
        if (every(network.duplicateEvery, sequence)) udp.pending.push(delivery);
      }

      if (now < http.ready) return;
      const id = ++http.sent;
      const httpSnapshot = { ...this.base, ...snapshot };
      const body = JSON.stringify({ realtime: true, session: 1, sequence: id, ...httpSnapshot });
      http.bytes += body.length;
      const lost = every(network.dropCommandEvery, id);
      http.ready = now + 2 * network.delayMs +
        (lost || every(network.dropResponseEvery, id) ? 100 : 0);
      if (!lost) http.pending = { receiveAt: now + network.delayMs, snapshot: httpSnapshot };
    });

    if (!this.cadence.running) {
      udp.pending.length = 0;
      http.pending = null;
      udp.sample = http.sample = this.base;
      return;
    }
    for (const delivery of udp.pending.sort((a, b) => a.receiveAt - b.receiveAt)) {
      if (delivery.receiveAt > now) break;
      if (delivery.sequence <= udp.sequence) continue;
      udp.sequence = delivery.sequence;
      udp.sample = { ...this.base, ...delivery.snapshot };
      udp.accepted++;
    }
    udp.pending = udp.pending.filter(delivery => delivery.receiveAt > now);
    receiveHttp();
  }
}
