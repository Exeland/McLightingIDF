'use strict';

const scanMapModel = typeof module !== 'undefined' ? require('./ledmap_model').LedMap : LedMap;
const scanRegistration = typeof module !== 'undefined' ? require('./ledmap_registration') :
    {CameraRegistration, cameraRegistrationLimits, cameraRegistrationPause};
const cameraScanRgb1 = Object.freeze({
    version:'RGB-1', method:'rgb-contrast', signature:Object.freeze([0.04, 1, 0.05]),
    illumination:Object.freeze({color:0x00ff00, brightness:64}),
    threshold:12, compensate:true, algorithm:'ambiguity', ambiguityRatio:0.8, delay:400
});
const cameraScanConfig = Object.freeze({...cameraScanRgb1, version:'RGB-2',
    signature:Object.freeze([1, 0.04, 1]), illumination:Object.freeze({color:0xff00ff, brightness:64}),
    retryOriginalOff:true});
const cameraScanCandidates = Object.freeze([cameraScanConfig, cameraScanRgb1]);

function probeIndexes(count) {
    return [...new Set([0.25, 0.75].map(fraction => Math.round((count - 1) * fraction)))];
}

function chooseScanColor(candidates, probes) {
    const [fallback, ...others] = candidates;
    const found = points => points.every(p => p.status === 'FOUND');
    const conflict = new Set();
    for (const [index, points] of probes) {
        const accepted = points.filter(p => p.status === 'FOUND');
        if (accepted.some(a => accepted.some(b => Math.hypot(a.grid[0]-b.grid[0], a.grid[1]-b.grid[1]) > 1)))
            conflict.add(index);
    }
    const rows = [...probes.values()];
    const reliable = p => p && p.reason !== 'REGISTRATION_FAILED';
    const candidate = !conflict.size && rows.length === 2 && others.find((_, i) =>
        rows.every(p => reliable(p[0]) && reliable(p[i+1])) &&
        found(rows.map(p => p[i+1])) && !found(rows.map(p => p[0])));
    const main = candidate || fallback;
    const alternative = candidates.find((option, i) => option !== main &&
        [...probes].some(([index, points]) => !conflict.has(index) && points[i]?.status === 'FOUND'));
    return {main, alternative, conflict, reason:conflict.size ? 'conflict' : candidate ? 'better' : 'fallback'};
}

function colorDirection(signature) {
    const [r,g,b] = signature;
    const mean = (r + g + b) / 3;
    const norm = Math.hypot(r - mean, g - mean, b - mean);
    return norm > 1e-12 ? [(r - mean) / norm, (g - mean) / norm, (b - mean) / norm] : null;
}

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
        const {delta} = this;
        this.sample(pixels, delta);
        for (let i = 0; i < delta.length; i++) delta[i] = Math.max(0, delta[i] - this.background[i]);
        return this.detectDelta(threshold, algorithm, diagnostic);
    }

    async alignedDifference(reference, current, backgroundShift, currentShift, target, signal, scale = 3, direction) {
        const {width, height, w, h} = this;
        const bx = backgroundShift.dx, by = backgroundShift.dy;
        const dx = currentShift.dx, dy = currentShift.dy;
        const minX = Math.max(0, -bx, -dx), maxX = Math.min(w, w - bx, w - dx);
        const minY = Math.max(0, -by, -dy), maxY = Math.min(h, h - by, h - dy);
        const pause = scanRegistration.cameraRegistrationPause(signal);
        for (let y = 0; y < height; y++) {
            const y0 = this.yEdge(y), y1 = this.yEdge(y + 1);
            const top = Math.max(y0, minY), bottom = Math.min(y1, maxY);
            for (let x = 0; x < width; x++) {
                const x0 = this.xEdge(x), x1 = this.xEdge(x + 1);
                const left = Math.max(x0, minX), right = Math.min(x1, maxX);
                const index = y * width + x;
                target[index] = 0;
                if (right <= left || bottom <= top) continue;
                const count = (right - left) * (bottom - top);
                if (count < (x1 - x0) * (y1 - y0) * scanRegistration.cameraRegistrationLimits.cellCoverage) continue;
                let sum = 0;
                for (let row = top; row < bottom; row++) {
                    let a = (row + by) * w + left + bx, b = (row + dy) * w + left + dx;
                    if (direction) {
                        const [red,green,blue] = direction;
                        a *= 4;
                        b *= 4;
                        for (let col = left; col < right; col++, a += 4, b += 4)
                            sum += (current[b] - reference[a]) * red +
                                (current[b + 1] - reference[a + 1]) * green +
                                (current[b + 2] - reference[a + 2]) * blue;
                    } else {
                        for (let col = left; col < right; col++, a++, b++)
                            sum += Math.max(current[b] - reference[a], 0);
                    }
                }
                target[index] = direction ? Math.max(0, sum / count) : sum / (count * scale);
            }
            const waiting = pause();
            if (waiting) await waiting;
        }
    }

    detectDelta(threshold, algorithm = 'global', diagnostic = false) {
        const {delta, width} = this;
        let maximum = 0, main = 0;
        for (let i = 0; i < delta.length; i++) {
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
        if (algorithm === 'ambiguity' && peaks.secondValue >= maximum * cameraScanConfig.ambiguityRatio)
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

async function scanBrightness(rgba, target, signal) {
    const pause = scanRegistration.cameraRegistrationPause(signal);
    for (let start = 0; start < target.length; start += 65536) {
        const end = Math.min(start + 65536, target.length);
        for (let i = start, p = 4 * start; i < end; i++, p += 4)
            target[i] = rgba[p] + rgba[p + 1] + rgba[p + 2];
        const waiting = pause();
        if (waiting) await waiting;
    }
}

async function scanCamera({http, camera, signal, settings, prepare, framePixels, update, starting, stopping,
    diagnosticIndex, selecting, originalRegistration, saveRegistration, displayFrame, automaticRetries = false,
    stage, record, candidates, colorStatus}) {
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
    const capture = async (action, index, config = settings) => {
        active();
        const illumination = action === 'select' ? config.illumination : undefined;
        const command = await http.identify(action, index, illumination);
        active();
        const deadline = performance.now() + command.remaining_ms;
        if (!Number.isFinite(deadline) || command.remaining_ms <= settings.delay + 9000)
            throw new Error('camera_identify_expired');
        let settleTimer;
        try {
            await cameraStage(signal, () => new Promise(resolve => { settleTimer = setTimeout(resolve, settings.delay); }));
        } finally { clearTimeout(settleTimer); }
        const read = async () => {
            active();
            if (performance.now() >= deadline) throw new Error('camera_identify_expired');
            const bitmap = await camera.read(signal);
            try {
                active();
                if (performance.now() >= deadline) throw new Error('camera_identify_expired');
                const state = await http.status();
                active();
                if (state.last_id !== command.last_id || state.state !== command.state ||
                    state.device_count !== device.device_count || state.pending || !state.output_valid ||
                    state.remaining_ms <= 0 || performance.now() >= deadline ||
                    (action === 'select' && state.index !== index) ||
                    (illumination && (state.color !== command.color || state.brightness !== command.brightness)))
                    throw new Error('camera_identify_expired');
                return framePixels(bitmap, action);
            } finally { bitmap.close(); }
        };
        return {read, command};
    };
    // START can take effect even if its HTTP response is lost.
    let started = false;
    try {
        started = true;
        starting?.();
        await http.identify('start');
        const zero = {dx:0, dy:0};
        let registration = settings.compensate ? originalRegistration : undefined;
        const area = camera.width * camera.height;
        let background, backgroundRgb, shiftedBackground, grayscale, backgroundShift, pairRegistration;
        let off, passNumber = 0;
        const loadBackground = async (individual = false) => {
            const {read, command} = await capture('blackout');
            const pixels = await read();
            if (candidates && record) {
                const channels = Array.from({length:3}, () => new Uint32Array(256));
                let samples = 0;
                for (let p = 0; p < pixels.length; p += 64) {
                    for (let c = 0; c < 3; c++) channels[c][pixels[p+c]]++;
                    samples++;
                }
                record({type:'background', channels:channels.map(histogram => {
                    let total = 0, upper = 0;
                    while (upper < 255 && (total += histogram[upper]) < samples * 0.95) upper++;
                    return {headroom:255-upper, saturated:histogram[255]/samples};
                })});
            }
            off = {stream:camera.stream, frame:camera.lastFrames?.get(camera.stream)?.toString(),
                commandId:command.last_id};
            backgroundShift = zero;
            pairRegistration = undefined;
            if (settings.compensate) {
                background = registration ? (shiftedBackground ||= new Uint16Array(area)) : new Uint16Array(area);
                backgroundRgb = settings.method === 'rgb-contrast' ? pixels : undefined;
                await scanBrightness(pixels, background, signal);
                if (registration) {
                    backgroundShift = await registration.align(background, signal);
                    if (!backgroundShift.ok) throw new Error('camera_scan_full_required');
                } else {
                    registration = new scanRegistration.CameraRegistration(background, camera.width, camera.height, 3);
                    await registration.prepare(signal);
                    active();
                    saveRegistration?.(registration);
                }
                if (individual) {
                    pairRegistration = new scanRegistration.CameraRegistration(background, camera.width, camera.height, 3);
                    await pairRegistration.prepare(signal);
                }
                grayscale ||= new Uint16Array(area);
            } else {
                if (originalRegistration) grid.background.set(originalRegistration.background);
                else {
                    grid.sample(pixels, grid.background);
                    saveRegistration?.({background:grid.background});
                }
            }
            active();
            if (settings.compensate || !originalRegistration) displayFrame?.(backgroundShift);
        };
        const diagnostic = diagnosticIndex !== undefined;
        const rawDelta = diagnostic && settings.compensate ? new Float64Array(grid.delta.length) : null;
        let failures = 0;
        const directions = new Map((candidates || [settings]).map(config => [config,
            config.method === 'rgb-contrast' ? colorDirection(config.signature) : null]));
        let selection, probes;
        const recognize = async (index, config, probe, reason) => {
            active();
            selecting?.(index);
            colorStatus?.({type:'measurement', color:config.illumination?.color, reason});
            const direction = directions.get(config);
            const {read:readSelected, command} = await capture('select', index, config);
            let detected, alignment, currentRgb, shift = zero, processingMs = 0;
            const registrations = record ? [] : null;
            if (registration) {
                for (let attempt = 0; attempt < 2; attempt++) {
                    const pixels = await readSelected();
                    const started = performance.now();
                    if (direction) currentRgb = pixels;
                    await scanBrightness(pixels, grayscale, signal);
                    alignment = await (pairRegistration || registration).align(grayscale, signal);
                    if (pairRegistration && alignment.ok) {
                        // Compose this pair's two transforms once. Each OFF is
                        // independently registered against the original reference.
                        const dx = backgroundShift.dx + alignment.dx, dy = backgroundShift.dy + alignment.dy;
                        const beyond = Math.max(Math.abs(dx), Math.abs(dy)) >= registration.range;
                        alignment = {...alignment, dx, dy, ok:!beyond, reason:beyond ? 'limit' : null,
                            overlap:(1 - Math.abs(dx) / grid.w) * (1 - Math.abs(dy) / grid.h)};
                    }
                    processingMs += performance.now() - started;
                    registrations?.push(alignment);
                    if (alignment.ok) break;
                }
                const started = performance.now();
                const reference = direction ? backgroundRgb : background;
                const current = direction ? currentRgb : grayscale;
                if (rawDelta) await grid.alignedDifference(reference, current, zero, zero, rawDelta, signal, 3, direction);
                if (alignment.ok) {
                    shift = alignment;
                    await grid.alignedDifference(reference, current, backgroundShift, shift, grid.delta, signal, 3, direction);
                    detected = grid.detectDelta(settings.threshold, settings.algorithm, diagnostic || probe);
                    failures = 0;
                } else {
                    grid.delta.fill(0);
                    detected = {status:'AMBIGUOUS', maximum:0, reason:'REGISTRATION_FAILED'};
                    failures++;
                }
                processingMs += performance.now() - started;
            } else {
                detected = grid.detect(await readSelected(), settings.threshold, settings.algorithm, diagnostic);
            }
            active();
            if (!probe && (!alignment || alignment.ok)) displayFrame?.(shift);
            const point = {index, ...detected, ...(alignment ? {registration:alignment} : {}),
                ...(diagnostic ? {processingMs, illumination:{color:command.color, brightness:command.brightness}} : {})};
            if (!probe && selection?.conflict.has(index)) {
                delete point.image;
                delete point.grid;
                point.main = point.second = null;
                point.status = 'AMBIGUOUS';
                point.reason = 'COLOR_CONFLICT';
            }
            if (!probe && !diagnostic) results[index] = point;
            record?.({version:config.version, pass:passNumber, index, off, probe, reason,
                requested:config.illumination, applied:{color:command.color, brightness:command.brightness},
                signature:config.signature, ncc:registrations, result:point,
                peakRatio:point.maximum ? (point.secondValue || 0)/point.maximum : null});
            if (!probe) update(point, grid, rawDelta);
            if (alignment?.reason === 'limit' || failures >= scanRegistration.cameraRegistrationLimits.consecutiveFailures)
                throw new Error('camera_registration_stabilize');
            return point;
        };
        const initial = diagnostic ? [diagnosticIndex] : results.flatMap((point, index) =>
            point.status === 'FOUND' ? [] : [index]);
        const problemIndexes = () => results.flatMap((point, index) =>
            (point.status === 'NOT_FOUND' || point.status === 'AMBIGUOUS') &&
                (!selection?.conflict.has(index) || originalRegistration) ? [index] : []);
        const runPass = async (name, indexes, backgroundMode = 'shared') => {
            if (!indexes.length) return;
            active();
            passNumber++;
            stage?.(name, indexes.length);
            if (backgroundMode === 'shared') await loadBackground();
            for (const index of indexes) {
                if (backgroundMode === 'individual') await loadBackground(true);
                const main = selection?.main || settings;
                const alternate = name === 'retry' && results[index].reason !== 'REGISTRATION_FAILED' && selection?.alternative;
                const cached = name === 'main' && !selection?.conflict.has(index) &&
                    probes?.get(index)?.[candidates.indexOf(main)];
                if (cached?.status === 'FOUND') {
                    active();
                    results[index] = cached;
                    update(cached, grid, null, true);
                } else await recognize(index, alternate || main, false, alternate ? 'alternate' : 'same');
            }
        };
        const adaptive = candidates?.length > 1 && settings.compensate && !diagnostic && !originalRegistration;
        if (adaptive) {
            await loadBackground();
            probes = new Map();
            stage?.('probe', probeIndexes(results.length).length * candidates.length);
            for (const index of probeIndexes(results.length)) {
                const points = [];
                for (const config of candidates) points.push(await recognize(index, config, true, 'probe'));
                probes.set(index, points);
            }
            selection = chooseScanColor(candidates, probes);
            const decision = {type:'decision', color:selection.main.illumination.color,
                reason:selection.reason, conflicts:[...selection.conflict]};
            record?.(decision);
            colorStatus?.(decision);
        }
        await runPass(diagnostic ? 'diagnostic' : originalRegistration ? 'manual' : 'main', initial,
            adaptive ? 'original' : 'shared');
        if (automaticRetries && settings.compensate && !diagnostic && !originalRegistration) {
            if (settings.retryOriginalOff) await runPass('retry', problemIndexes(), 'original');
            else {
                await runPass('retry1', problemIndexes());
                await runPass('retry2', problemIndexes(), 'individual');
            }
        }
    } finally {
        if (started) {
            try { await http.identify('stop'); }
            catch (_) { stopping(); }
        }
    }
}

if (typeof module !== 'undefined')
    module.exports = {FreshCamera, CameraGrid, cameraResultMap, scanCamera, cameraScanConfig, cameraScanRgb1,
        cameraScanCandidates, colorDirection, probeIndexes, chooseScanColor};
