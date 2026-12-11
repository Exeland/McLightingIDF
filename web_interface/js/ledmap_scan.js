'use strict';

const scanMapModel = typeof module !== 'undefined' ? require('./ledmap_model').LedMap : LedMap;

function cameraStage(signal, work, onTimeout, limit = 3000) {
    return new Promise((resolve, reject) => {
        const cancel = () => fail(new Error('camera_scan_cancelled'));
        const timer = setTimeout(() => {
            fail(new Error('camera_timeout'));
            onTimeout?.();
        }, limit);
        const clean = () => {
            clearTimeout(timer);
            signal.removeEventListener('abort', cancel);
        };
        const fail = error => { clean(); reject(error); };
        if (signal.aborted) { cancel(); return; }
        signal.addEventListener('abort', cancel, {once:true});
        Promise.resolve().then(() => {
            if (!signal.aborted) return work();
        }).then(value => { clean(); resolve(value); }, fail);
    });
}

class FreshCamera {
    constructor(address, lastFrames = new Map()) {
        try { this.url = new URL(address); } catch (_) { throw new Error('camera_fresh_501'); }
        if (this.url.origin !== 'https://appassets.androidplatform.net' ||
            !/^\/camera\/snapshot\/[^/]+$/.test(this.url.pathname) ||
            this.url.username || this.url.password)
            throw new Error('camera_fresh_501');
        this.url.search = '?fresh=1';
        this.url.hash = '';
        this.lastFrames = lastFrames;
    }

    async read(signal) {
        if (this.pending || FreshCamera.request) throw new Error('camera_fresh_503');
        this.pending = true;
        const transport = new AbortController();
        const abort = () => transport.abort();
        let response, bitmap, decoding = false;
        try {
            response = await cameraStage(signal, () => {
                const request = fetch(this.url, {
                    mode:'cors', credentials:'omit', cache:'no-store', redirect:'error', signal:transport.signal
                });
                // Keep the slot occupied if cancellation wins the race against fetch.
                FreshCamera.request = request.catch(() => {});
                FreshCamera.request.then(() => { FreshCamera.request = undefined; });
                return request;
            }, abort);
            if (response.status !== 200)
                throw new Error([403,409,501,503,504].includes(response.status)
                    ? 'camera_fresh_' + response.status : 'camera_receive');
            const stream = response.headers.get('X-Camera-Stream-Id');
            const frame = response.headers.get('X-Camera-Frame-Id');
            if (!stream || !frame || !/^\d+$/.test(frame)) throw new Error('camera_contract');
            if (this.stream !== undefined && stream !== this.stream) throw new Error('camera_fresh_409');
            const id = BigInt(frame);
            const previous = this.lastFrames.get(stream);
            if (previous !== undefined && id <= previous) throw new Error('camera_contract');
            const jpeg = await cameraStage(signal, () => readCameraJpeg(response), abort);
            decoding = true;
            bitmap = await cameraStage(signal, async () => {
                let image;
                try { image = await createImageBitmap(jpeg); }
                catch (_) { throw new Error('camera_format'); }
                if (!decoding || signal.aborted) image.close();
                return image;
            }, () => { decoding = false; });
            if (signal.aborted) throw new Error('camera_scan_cancelled');
            if (bitmap.width * bitmap.height > 8 * 1024 * 1024) throw new Error('camera_size');
            if (this.width !== undefined && (bitmap.width !== this.width || bitmap.height !== this.height))
                throw new Error('camera_geometry_changed');
            this.stream = stream;
            this.lastFrames.set(stream, id);
            this.width = bitmap.width;
            this.height = bitmap.height;
            const accepted = bitmap;
            bitmap = undefined;
            return accepted;
        } finally {
            decoding = false;
            bitmap?.close();
            abort();
            this.pending = false;
        }
    }
}

async function readCameraJpeg(response) {
    if (response.headers.get('Content-Type')?.split(';')[0].trim().toLowerCase() !== 'image/jpeg' || !response.body)
        throw new Error('camera_format');
    const reader = response.body.getReader(), chunks = [];
    let size = 0;
    try {
        for (;;) {
            const {value, done} = await reader.read();
            if (done) break;
            size += value.byteLength;
            if (size > 4 * 1024 * 1024) throw new Error('camera_size');
            chunks.push(value);
        }
    } finally { reader.releaseLock(); }
    const jpeg = new Blob(chunks, {type:'image/jpeg'});
    const magic = new Uint8Array(await jpeg.slice(0, 3).arrayBuffer());
    if (magic[0] !== 255 || magic[1] !== 216 || magic[2] !== 255) throw new Error('camera_format');
    return jpeg;
}

class CameraGrid {
    constructor(w, h, nx) {
        const ny = Math.max(1, Math.round(nx * h / w));
        const scale = Math.min(1, w / nx, h / ny, 256 / ny);
        this.width = Math.max(1, Math.floor(nx * scale));
        this.height = Math.max(1, Math.floor(ny * scale));
        this.w = w;
        this.h = h;
        const length = this.width * this.height;
        this.background = new Float64Array(length);
        this.delta = new Float64Array(length);
        this.visited = new Uint8Array(length);
        this.plateau = new Int32Array(length);
    }

    xEdge(x) { return Math.floor(x * this.w / this.width); }
    yEdge(y) { return Math.floor(y * this.h / this.height); }

    sample(pixels, target) {
        const {width, height, w} = this;
        for (let y = 0; y < height; y++) {
            const top = this.yEdge(y), bottom = this.yEdge(y + 1);
            for (let x = 0; x < width; x++) {
                const left = this.xEdge(x), right = this.xEdge(x + 1);
                let sum = 0;
                for (let row = top; row < bottom; row++) {
                    for (let p = (row * w + left) * 4; p < (row * w + right) * 4; p += 4)
                        sum += pixels[p] + pixels[p + 1] + pixels[p + 2];
                }
                target[y * width + x] = sum / (3 * (bottom - top) * (right - left));
            }
        }
    }

    neighbors(index, visit) {
        const x = index % this.width, y = Math.floor(index / this.width);
        for (let row = Math.max(0, y - 1); row <= Math.min(this.height - 1, y + 1); row++)
            for (let col = Math.max(0, x - 1); col <= Math.min(this.width - 1, x + 1); col++)
                visit(row * this.width + col, col, row);
    }

    peak(index, insidePrimary) {
        const {delta, visited, plateau} = this;
        const value = delta[index];
        let length = 1, local = true, outside = false;
        plateau[0] = index;
        visited[index] = 1;
        for (let i = 0; i < length; i++) {
            this.neighbors(plateau[i], (neighbor, x, y) => {
                if (delta[neighbor] > value) local = false;
                if (delta[neighbor] !== value) return;
                if (!insidePrimary(x, y)) outside = true;
                if (visited[neighbor]) return;
                visited[neighbor] = 1;
                plateau[length++] = neighbor;
            });
        }
        return local && outside;
    }

    cellCenter(index) {
        const x = index % this.width, y = Math.floor(index / this.width);
        return [
            (this.xEdge(x) + this.xEdge(x + 1) - 1) / 2,
            (this.yEdge(y) + this.yEdge(y + 1) - 1) / 2
        ];
    }

    detect(pixels, threshold, algorithm = 'global', diagnostic = false) {
        const {delta, width, height} = this;
        this.sample(pixels, delta);
        let maximum = 0, main = 0;
        for (let i = 0; i < delta.length; i++) {
            delta[i] = Math.max(0, delta[i] - this.background[i]);
            if (delta[i] > maximum) { maximum = delta[i]; main = i; }
        }
        const peaks = {maximum, main:maximum ? this.cellCenter(main) : null, second:null, secondValue:0};
        const mx = main % width, my = Math.floor(main / width);
        const inside = (x, y) => Math.abs(x - mx) <= 1 && Math.abs(y - my) <= 1;
        if (maximum && (diagnostic || algorithm === 'ambiguity')) {
            this.visited.fill(0);
            this.peak(main, inside);
            for (let i = 0; i < delta.length; i++) {
                if (!this.visited[i] && delta[i] > peaks.secondValue && this.peak(i, inside)) {
                    peaks.second = this.cellCenter(i);
                    peaks.secondValue = delta[i];
                }
            }
        }
        if (!maximum || maximum < threshold) return {status:'NOT_FOUND', ...peaks};
        if (algorithm === 'ambiguity' && peaks.secondValue >= maximum * 0.8)
            return {status:'AMBIGUOUS', ...peaks};
        let sx = 0, sy = 0, px = 0, py = 0, weight = 0;
        this.neighbors(main, (i, x, y) => {
            const value = delta[i];
            if (value < threshold) return;
            sx += x * value;
            sy += y * value;
            const [cx,cy] = this.cellCenter(i);
            px += cx * value;
            py += cy * value;
            weight += value;
        });
        return {status:'FOUND', ...peaks, grid:[sx / weight, sy / weight], image:[px / weight, py / weight]};
    }
}

function cameraResultMap(grid, points) {
    const {width, height} = grid;
    return {width, height, points:points.map(point => point.status === 'FOUND'
        ? [Math.min(width - 1, Math.max(0, Math.round(point.grid[0]))),
            Math.min(height - 1, Math.max(0, Math.round(point.grid[1])))] : null)};
}

async function scanCamera({http, camera, signal, settings, prepare, framePixels, update, starting, stopping,
    diagnosticIndex, selecting}) {
    const active = () => {
        if (signal.aborted) throw new Error('camera_scan_cancelled');
    };
    const probe = await camera.read(signal);
    probe.close();
    active();
    const device = await http.status();
    active();
    if (!scanMapModel.integer(device.device_count, 1, scanMapModel.max)) throw new Error('map_bad_count');
    if (diagnosticIndex !== undefined && !scanMapModel.integer(diagnosticIndex, 0, device.device_count - 1))
        throw new Error('camera_scan_bad_index');
    const grid = new CameraGrid(camera.width, camera.height, settings.nx);
    const results = await prepare(device.device_count, grid);
    active();
    const capture = async (action, index) => {
        active();
        const command = await http.identify(action, index);
        active();
        const deadline = performance.now() + command.remaining_ms;
        if (!Number.isFinite(deadline) || command.remaining_ms <= settings.delay + 9000)
            throw new Error('camera_identify_expired');
        let settleTimer;
        try {
            await cameraStage(signal, () => new Promise(resolve => { settleTimer = setTimeout(resolve, settings.delay); }));
        } finally { clearTimeout(settleTimer); }
        const bitmap = await camera.read(signal);
        try {
            active();
            if (performance.now() >= deadline) throw new Error('camera_identify_expired');
            const state = await http.status();
            active();
            if (state.last_id !== command.last_id || state.state !== command.state ||
                state.device_count !== device.device_count || state.pending || !state.output_valid ||
                state.remaining_ms <= 0 || performance.now() >= deadline ||
                (action === 'select' && state.index !== index))
                throw new Error('camera_identify_expired');
            return framePixels(bitmap, action);
        } finally { bitmap.close(); }
    };
    // START can take effect even if its HTTP response is lost.
    let started = false;
    try {
        started = true;
        starting?.();
        await http.identify('start');
        grid.sample(await capture('blackout'), grid.background);
        const indexes = diagnosticIndex === undefined ? results.map((_, index) => index) : [diagnosticIndex];
        for (const index of indexes) {
            if (diagnosticIndex === undefined && results[index].status === 'FOUND') continue;
            active();
            selecting?.(index);
            const pixels = await capture('select', index);
            active();
            const point = {index, ...grid.detect(pixels, settings.threshold, settings.algorithm, Boolean(selecting))};
            if (diagnosticIndex === undefined) results[index] = point;
            update(point, grid);
        }
    } finally {
        if (started) {
            try { await http.identify('stop'); }
            catch (_) { stopping(); }
        }
    }
}

if (typeof module !== 'undefined')
    module.exports = {FreshCamera, CameraGrid, cameraResultMap, scanCamera};
