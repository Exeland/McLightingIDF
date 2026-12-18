'use strict';

class CameraSource {
    constructor(canvas, update) {
        this.canvas = canvas;
        this.update = update;
    }

    connect(address, expectedStream) {
        let url;
        try { url = new URL(address); } catch (_) { throw new Error('camera_unconfigured'); }
        if (!['http:', 'https:'].includes(url.protocol) || url.username || url.password)
            throw new Error('camera_unconfigured');
        this.stop();
        this.session = {url, controller: new AbortController(), expectedStream,
            streamDeadline:expectedStream ? performance.now() + 3000 : undefined};
        this.capture(false);
    }

    capture(single = true) {
        const session = this.session;
        if (!session) return;
        session.single = single;
        if (session.pending) return;
        clearTimeout(session.timer);
        this.read(session);
    }

    async read(session) {
        session.pending = true;
        const controller = new AbortController();
        const cancel = () => controller.abort();
        session.controller.signal.addEventListener('abort', cancel, {once:true});
        let timedOut = false, bitmap;
        const remaining = session.expectedStream ? session.streamDeadline - performance.now() : 8000;
        const timeout = setTimeout(() => { timedOut = true; cancel(); }, Math.max(0, remaining));
        try {
            const response = await fetch(session.url, {
                mode:'cors', credentials:'omit', cache:'no-store', signal:controller.signal
            }).catch(error => {
                if (error instanceof TypeError) throw new Error('camera_network');
                throw error;
            });
            const stream = response.headers.get('X-Camera-Stream-Id');
            if (session.expectedStream && (response.status === 503 ||
                (response.ok && stream !== session.expectedStream))) {
                if (performance.now() >= session.streamDeadline) throw new Error('camera_zoom_failed');
                session.timer = setTimeout(() => this.read(session), 100);
                return;
            }
            if (!response.ok) throw new Error(response.status === 503 ? 'camera_unavailable' : 'camera_receive');
            const jpeg = await readCameraJpeg(response);
            try { bitmap = await createImageBitmap(jpeg); }
            catch (_) { throw new Error('camera_format'); }
            if (this.session !== session) return;
            if (timedOut || (session.expectedStream && performance.now() >= session.streamDeadline))
                throw new Error('camera_timeout');
            if (bitmap.width * bitmap.height > 8 * 1024 * 1024) throw new Error('camera_size');
            const canvas = this.canvas;
            if (canvas.width !== bitmap.width) canvas.width = bitmap.width;
            if (canvas.height !== bitmap.height) canvas.height = bitmap.height;
            try {
                canvas.getContext('2d').drawImage(bitmap, 0, 0);
                this.pixels(1, 1);
            } catch (_) { throw new Error('camera_pixels'); }
            const now = performance.now();
            const fps = session.last && !session.single ? 1000 / (now - session.last) : 0;
            session.last = session.single ? undefined : now;
            session.expectedStream = undefined;
            this.update(session.single ? 'camera_captured' : 'camera_ready', {width:canvas.width, height:canvas.height, fps, stream});
            if (this.session === session && !session.single)
                session.timer = setTimeout(() => this.read(session), 100);
        } catch (error) {
            if (this.session !== session) return;
            this.stop();
            this.update(timedOut ? 'camera_timeout' : /^camera_/.test(error.message) ? error.message : 'camera_receive');
        } finally {
            bitmap?.close();
            controller.abort();
            clearTimeout(timeout);
            session.controller.signal.removeEventListener('abort', cancel);
            session.pending = false;
        }
    }

    pixels(width = this.canvas.width, height = this.canvas.height) {
        return this.canvas.getContext('2d').getImageData(0, 0, width, height);
    }

    stop(clear = true) {
        const session = this.session;
        this.session = undefined;
        if (session) {
            clearTimeout(session.timer);
            session.controller.abort();
        }
        if (clear) this.canvas.width = this.canvas.height = 0;
    }
}

function cameraZoomState(value) {
    if (!value?.supported || !value.available ||
        ![value.min, value.max, value.current].every(Number.isFinite) ||
        value.min <= 0 || value.max <= value.min || value.current < value.min || value.current > value.max)
        return null;
    return value;
}

function bindMapCamera(section, signal, editor) {
    const get = name => section.querySelector('[data-camera-role="' + name + '"]');
    const url = get('url'), device = get('device'), resolution = get('resolution');
    const connect = get('connect'), capture = get('capture'), resume = get('resume');
    const preview = get('preview'), image = get('scan-image'), markers = get('scan-markers');
    const context = image.getContext('2d'), rawContext = preview.getContext('2d', {willReadFrequently:true});
    const overlay = markers.getContext('2d');
    const message = get('scan-status'), gridWidth = get('scan-nx');
    const appMode = document.documentElement.classList.contains('app-mode');
    const storageKey = 'mclighting.camera.snapshotUrl';
    const lastFrames = new Map();
    const camera = new CameraSource(preview, renderCamera);
    const layers = ['grid','numbers','points'].map(layer => get('layer-' + layer));
    const statusKeys = ['FOUND','AMBIGUOUS','NOT_FOUND','PENDING'];
    const lists = new Map();
    for (const key of statusKeys) {
        const detail = element('details', '', 'settings-section');
        const summary = element('summary', '');
        const indices = element('p', '');
        detail.append(summary, indices);
        get('scan-results').append(detail);
        lists.set(key, {summary, indices});
    }
    let adapter, task, result, latest, activeGrid, previewGrid;
    let passProgress, passHistory = [];
    let diagnosticRecords = [];
    let returning = false, pausedPreview = false, stopVisible = true, stopUnconfirmed = false;
    let displayedGeometry, displayX = 0, displayY = 0;
    let zoom, zoomPhase, zoomTarget, zoomStream, zoomRequest = 0;
    const zoomRange = get('zoom-range'), zoomReset = get('zoom-reset');
    const source = () => adapter?.url || url.value.trim();
    const cancelScan = () => { task?.controller.abort(); return task?.done; };
    const controls = [device, resolution, url, connect, capture, resume, get('diag-index')];
    const diagnosticCanvases = ['background','current','aligned','raw-delta','delta'].map(role => get('diag-' + role));
    try { url.value = localStorage.getItem(storageKey) || ''; } catch (_) { /* Optional storage. */ }
    const save = () => {
        try { localStorage.setItem(storageKey, url.value.trim()); } catch (_) { /* Optional storage. */ }
    };
    url.addEventListener('change', save, {signal});

    function scanControls() {
        const locked = Boolean(task) || returning;
        const zoomBusy = ['applying','verifying','connecting'].includes(zoomPhase);
        const blocked = locked || Boolean(zoomPhase);
        get('scan-start').disabled = get('diag-start').disabled = blocked;
        get('scan-stop').disabled = !task || task.controller.signal.aborted;
        get('floating-stop').hidden = stopVisible || get('scan-stop').disabled;
        get('scan-repeat').disabled = blocked || !result?.geometry || !result.registration ||
            result.points.every(p => p.status === 'FOUND');
        get('scan-apply').disabled = locked || !result;
        get('scan-crop').disabled = locked;
        gridWidth.disabled = locked;
        for (const control of controls) control.disabled = locked || zoomBusy;
        capture.hidden = !resume.hidden;
        if (!locked && !zoomBusy) {
            capture.disabled = !camera.session;
            url.disabled = Boolean(camera.session) || pausedPreview;
        }
        get('zoom').hidden = !zoom;
        if (zoom) {
            const value = zoomTarget ?? zoom.current;
            const disabled = locked || ['failed','connecting'].includes(zoomPhase) || !(camera.session || pausedPreview);
            zoomRange.min = zoom.min;
            zoomRange.max = zoom.max;
            zoomRange.value = value;
            zoomRange.disabled = disabled;
            get('zoom-value').textContent = zoom.current.toFixed(2).replace(/\.?0+$/, '') + '×';
            get('zoom-out').disabled = disabled || value <= zoom.min;
            get('zoom-in').disabled = disabled || value >= zoom.max;
            zoomReset.hidden = zoom.min > 1 || zoom.max < 1;
            zoomReset.disabled = disabled || value === 1;
        }
    }

    async function setZoom(ratio) {
        if (!zoom || task || returning || zoomPhase === 'failed' || !(camera.session || pausedPreview) ||
            !Number.isFinite(ratio) || ratio < zoom.min || ratio > zoom.max ||
            ratio === (zoomTarget ?? zoom.current)) return;
        const request = ++zoomRequest;
        zoomTarget = ratio;
        zoomPhase = 'applying';
        pausedPreview = true;
        camera.stop();
        preview.hidden = image.hidden = true;
        displayedGeometry = undefined;
        activeGrid = latest = undefined;
        const hadResults = Boolean(result);
        if (result) result.geometry = result.registration = undefined;
        drawOverlay();
        message.textContent = lang(hadResults ? 'camera_zoom_wait_results' : 'camera_zoom_wait');
        scanControls();
        try {
            const confirmed = await adapter.setZoomRatio(ratio);
            if (request !== zoomRequest || signal.aborted) return;
            zoom = cameraZoomState(confirmed);
            if (!zoom || typeof confirmed.streamId !== 'string' || !confirmed.streamId)
                throw new Error('camera_zoom_failed');
            zoomTarget = undefined;
            zoomStream = confirmed.streamId;
            zoomPhase = 'verifying';
            camera.connect(source(), zoomStream);
            scanControls();
        } catch (_) {
            if (request !== zoomRequest || signal.aborted) return;
            zoomFailed();
        }
    }

    function zoomFailed() {
        stopPreview();
        zoomPhase = 'failed';
        message.textContent = lang('camera_zoom_failed');
        scanControls();
    }

    function drawOverlay() {
        const frame = image.hidden ? preview : image;
        const w = frame.width, h = frame.height;
        markers.hidden = frame.hidden || !w || !h;
        if (markers.hidden) { get('grid-size').textContent = ''; return; }
        if (markers.width !== w || markers.height !== h) {
            markers.width = w;
            markers.height = h;
        }
        const nx = get('scan-nx').valueAsNumber;
        if (LedMap.integer(nx, 16, 128) && (!previewGrid || previewGrid.w !== w ||
            previewGrid.h !== h || previewGrid.requestedWidth !== nx)) {
            previewGrid = new CameraGrid(w, h, nx);
            previewGrid.requestedWidth = nx;
        }
        const grid = frame === image && activeGrid ? activeGrid : LedMap.integer(nx, 16, 128) ? previewGrid : null;
        const dx = frame === image ? displayX : 0, dy = frame === image ? displayY : 0;
        get('grid-size').textContent = grid ? grid.width + ' × ' + grid.height : '';
        overlay.clearRect(0, 0, w, h);
        if (grid && layers[0].checked) {
            overlay.strokeStyle = 'rgba(255,255,255,.35)';
            overlay.lineWidth = Math.max(1, w / 650);
            overlay.beginPath();
            for (let x = 1; x < grid.width; x++) {
                const px = grid.xEdge(x) + dx;
                overlay.moveTo(px, Math.max(0, dy)); overlay.lineTo(px, Math.min(h, h + dy));
            }
            for (let y = 1; y < grid.height; y++) {
                const py = grid.yEdge(y) + dy;
                overlay.moveTo(Math.max(0, dx), py); overlay.lineTo(Math.min(w, w + dx), py);
            }
            overlay.stroke();
        }
        if (frame !== image) return;
        const font = Math.max(12, Math.round(w / 40)), radius = font / 4;
        overlay.font = font + 'px sans-serif';
        overlay.lineWidth = Math.max(2, font / 7);
        const found = result && result.geometry === displayedGeometry ? result.points : [];
        for (const point of found) {
            if (point.status !== 'FOUND') continue;
            const x = point.image[0] + dx, y = point.image[1] + dy;
            if (x < 0 || x >= w || y < 0 || y >= h) continue;
            if (layers[2].checked) {
                overlay.strokeStyle = '#36e36e';
                overlay.beginPath();
                overlay.arc(x + 0.5, y + 0.5, radius, 0, 2 * Math.PI);
                overlay.stroke();
            }
            if (layers[1].checked) {
                overlay.strokeStyle = '#000';
                overlay.fillStyle = '#fff';
                const tx = Math.max(0, Math.min(w - overlay.measureText(point.index).width, x + radius));
                const ty = Math.max(font, Math.min(h - 1, y + radius));
                overlay.strokeText(point.index, tx, ty);
                overlay.fillText(point.index, tx, ty);
            }
        }
        if (!latest) return;
        const cross = (point, color, size) => {
            if (!point) return;
            const x = point[0] + dx, y = point[1] + dy;
            overlay.strokeStyle = color;
            overlay.beginPath();
            overlay.moveTo(x - size, y); overlay.lineTo(x + size, y);
            overlay.moveTo(x, y - size); overlay.lineTo(x, y + size);
            overlay.stroke();
        };
        cross(latest.main, '#ffe447', radius * 2);
        if (get('diagnostics').open) cross(latest.second, '#ff983e', radius * 1.5);
    }

    function renderResults() {
        const points = result?.points || [];
        const groups = new Map(statusKeys.map(key => [key, []]));
        for (const point of points) groups.get(point.status).push(point.index);
        const processed = points.length - groups.get('PENDING').length;
        const total = passProgress?.total ?? points.length;
        const done = passProgress?.done ?? processed;
        get('scan-progress').max = total || 1;
        get('scan-progress').value = done;
        get('scan-count').textContent = done + ' / ' + total;
        get('scan-stats').textContent = statusKeys.map(key =>
            lang('camera_scan_short_' + key.toLowerCase()) + ' ' + groups.get(key).length).join(' · ');
        for (const [key, {summary, indices}] of lists) {
            const values = groups.get(key);
            summary.textContent = lang('camera_scan_' + key.toLowerCase()) + ' · ' + values.length;
            const failed = key === 'AMBIGUOUS' ? points.filter(p => p.reason === 'REGISTRATION_FAILED') : [];
            indices.textContent = (values.join(', ') || '—') + (failed.length
                ? ' · ' + lang('camera_registration_failed') + ' ' + failed.map(p => p.index).join(', ') : '');
        }
        drawOverlay();
    }

    function renderPassHistory() {
        get('diag-passes').textContent = passHistory.map(pass =>
            lang('camera_scan_stage_' + pass.name) + ' · ' +
            lang('camera_scan_short_found') + ' ' + pass.found + ' / ' + pass.done).join(' · ');
    }

    function diagnosticMap(canvas, grid, values, maximum) {
        canvas.width = grid.width;
        canvas.height = grid.height;
        const ctx = canvas.getContext('2d');
        const rgba = ctx.createImageData(grid.width, grid.height);
        for (let i = 0; i < values.length; i++) {
            const offset = i * 4;
            rgba.data[offset] = rgba.data[offset + 1] = rgba.data[offset + 2] =
                maximum ? 255 * values[i] / maximum : 0;
            rgba.data[offset + 3] = 255;
        }
        ctx.putImageData(rgba, 0, 0);
        canvas.parentElement.hidden = false;
    }

    function diagnosticFrame(canvas, source, dx = 0, dy = 0) {
        const scale = Math.min(1, 960 / Math.max(source.width, source.height));
        canvas.width = Math.max(1, Math.round(source.width * scale));
        canvas.height = Math.max(1, Math.round(source.height * scale));
        canvas.getContext('2d').drawImage(source, -dx * canvas.width / source.width,
            -dy * canvas.height / source.height, canvas.width, canvas.height);
        canvas.parentElement.hidden = false;
    }

    function showDiagnostic(point, grid, rawDelta) {
        const registration = point.registration;
        const before = rawDelta || grid.delta;
        let maximum = 0;
        for (let i = 0; i < before.length; i++) maximum = Math.max(maximum, before[i], grid.delta[i]);
        diagnosticMap(diagnosticCanvases[3], grid, before, maximum);
        if (registration?.ok) {
            diagnosticFrame(diagnosticCanvases[2], preview, registration.dx, registration.dy);
            diagnosticMap(diagnosticCanvases[4], grid, grid.delta, maximum);
        }
        const location = xy => xy ? '(' + xy.map(n => n.toFixed(1)).join(', ') + ')' : '—';
        get('diag-values').textContent = [
            'LED ' + point.index,
            lang('camera_scan_diag_applied') + ' #' + point.illumination.color.toUpperCase() +
                ' / ' + point.illumination.brightness,
            lang('camera_scan_diag_processing') + ' ' + point.processingMs.toFixed(1) + ' ms',
            lang('camera_scan_main_peak') + ' ' + point.maximum.toFixed(1) + ' ' + location(point.main),
            lang('camera_scan_second_peak') + ' ' + point.secondValue.toFixed(1) + ' ' + location(point.second),
            lang('camera_scan_ratio') + ' ' + (point.maximum ? (100 * point.secondValue / point.maximum).toFixed(1) + '%' : '—'),
            lang('camera_scan_' + point.status.toLowerCase()),
            ...(registration ? [
                'dx ' + registration.dx + ' px, dy ' + registration.dy + ' px',
                'NCC ' + (registration.ncc?.toFixed(3) ?? '—'),
                registration.ms.toFixed(1) + ' ms',
                lang(registration.ok ? 'camera_registration_ok' : 'camera_registration_' + registration.reason)
            ] : [])
        ].join(' · ');
    }

    function launch(repeat, diagnosticIndex) {
        if (task || returning || zoomPhase || !editor.available()) return;
        if (repeat && (!result?.geometry || !result.registration)) return;
        const diagnostic = diagnosticIndex !== undefined;
        if (repeat && !confirm(lang('camera_scan_confirm_position'))) return;
        if (!diagnostic && !repeat && result && !confirm(lang('camera_scan_replace'))) return;
        if (!gridWidth.reportValidity()) return;
        const options = Object.freeze({...cameraScanConfig, nx:gridWidth.valueAsNumber});
        const controller = new AbortController();
        task = {controller, diagnostic};
        get('diag-selection').textContent = '';
        get('diag-color').textContent = '';
        diagnosticRecords = [];
        get('diag-download').disabled = true;
        passProgress = undefined;
        if (!diagnostic) passHistory = [];
        renderPassHistory();
        editor.lock(true);
        pausedPreview ||= Boolean(camera.session);
        camera.stop(false);
        scanControls();
        message.textContent = lang('camera_scan_running');
        get('scan-index').textContent = '';
        latest = null;
        task.done = (async () => {
            let key = diagnostic ? 'camera_scan_measured' : 'camera_scan_done';
            let geometry;
            let stopFailed = false;
            try {
                const fresh = new FreshCamera(source(), lastFrames);
                if (zoomStream) fresh.stream = zoomStream;
                await scanCamera({
                    http:new MapHttp(), camera:fresh, signal:controller.signal, settings:options, diagnosticIndex,
                    automaticRetries:!repeat && !diagnostic,
                    candidates:!repeat && !diagnostic ? cameraScanCandidates : undefined,
                    colorStatus:entry => {
                        const field = get(entry.type === 'decision' ? 'diag-selection' : 'diag-color');
                        field.textContent = '#' + entry.color.toString(16).padStart(6,'0').toUpperCase() +
                            ' · ' + lang('camera_color_' + entry.reason) +
                            (entry.conflicts?.length ? ' · LED ' + entry.conflicts.join(', ') : '');
                    },
                    record:entry => {
                        diagnosticRecords.push(entry);
                        get('diag-download').disabled = false;
                        if (entry.probe) {
                            passProgress.done++;
                            if (entry.result.status === 'FOUND') passProgress.found++;
                            renderResults();
                            renderPassHistory();
                        }
                    },
                    stage:(name, total) => {
                        passProgress = {name,total,done:0,found:0};
                        if (!diagnostic) passHistory.push(passProgress);
                        message.textContent = lang('camera_scan_stage_' + name);
                        renderResults();
                        renderPassHistory();
                    },
                    originalRegistration:repeat ? result.registration : undefined,
                    saveRegistration:registration => { if (!diagnostic) result.registration = registration; },
                    prepare:async (count, grid) => {
                        geometry = JSON.stringify([fresh.url.href, fresh.stream, grid.w, grid.h,
                            grid.width, grid.height, count, options.version]);
                        if (repeat && result.geometry !== geometry) throw new Error('camera_scan_full_required');
                        if (!await editor.prepare(count)) throw new Error('map_identify_error');
                        if (controller.signal.aborted) throw new Error('camera_scan_cancelled');
                        activeGrid = grid;
                        if (!diagnostic && !repeat) result = {geometry, grid, points:Array.from({length:count}, (_, index) =>
                            ({index, status:'PENDING'}))};
                        diagnosticCanvases.forEach(canvas => {
                            canvas.parentElement.hidden = true;
                            canvas.width = canvas.height = 0;
                        });
                        get('diag-values').textContent = '';
                        renderResults();
                        if (!diagnostic) editor.checkpoint();
                        return result?.points;
                    },
                    framePixels:(bitmap, action) => {
                        preview.hidden = true;
                        if (preview.width !== bitmap.width || preview.height !== bitmap.height) {
                            preview.width = bitmap.width;
                            preview.height = bitmap.height;
                        }
                        rawContext.drawImage(bitmap, 0, 0);
                        if (diagnostic) diagnosticFrame(diagnosticCanvases[action === 'blackout' ? 0 : 1], preview);
                        return rawContext.getImageData(0, 0, bitmap.width, bitmap.height).data;
                    },
                    displayFrame:shift => {
                        if (image.width !== preview.width || image.height !== preview.height) {
                            image.width = preview.width;
                            image.height = preview.height;
                        }
                        context.drawImage(preview, 0, 0);
                        displayedGeometry = diagnostic ? null : geometry;
                        displayX = shift.dx;
                        displayY = shift.dy;
                        image.hidden = false;
                        preview.hidden = true;
                        get('status').textContent = lang('camera_ready');
                        drawOverlay();
                    },
                    selecting:index => {
                        get('scan-index').textContent = 'LED ' + index;
                    },
                    update:(point, grid, rawDelta, reused) => {
                        if (!reused) latest = point;
                        passProgress.done++;
                        if (point.status === 'FOUND') passProgress.found++;
                        if (diagnostic) showDiagnostic(point, grid, rawDelta);
                        renderResults();
                        renderPassHistory();
                        if (!diagnostic) editor.checkpoint();
                    },
                    starting:() => { task.started = true; stopUnconfirmed = false; },
                    stopping:() => { stopFailed = true; }
                });
            } catch (error) {
                key = controller.signal.aborted ? 'camera_scan_cancelled'
                    : /^(camera|map)_/.test(error.message) ? error.message : 'camera_scan_failed';
                if (repeat && key === 'camera_scan_full_required')
                    result.geometry = result.registration = undefined;
            } finally {
                task = undefined;
                stopUnconfirmed ||= stopFailed;
                const found = result?.points.filter(p => p.status === 'FOUND').length;
                if (key === 'camera_scan_done' && found !== result.points.length) key = 'camera_scan_incomplete';
                message.textContent = lang(key) + (stopUnconfirmed ? ' · ' + lang('camera_scan_stop_unknown') : '');
                resume.hidden = !pausedPreview;
                if (preview.hidden) preview.width = preview.height = 0;
                editor.lock(false);
                scanControls();
            }
        })();
    }

    function renderCamera(key, frame) {
        if (['verifying','connecting'].includes(zoomPhase) && !camera.session) { zoomFailed(); return; }
        if (frame && zoomPhase === 'verifying' && frame.stream === zoomStream) {
            zoomPhase = undefined;
            pausedPreview = false;
            message.textContent = result ? lang('camera_zoom_new_scan') : '';
        }
        if (frame && zoomPhase === 'connecting') zoomPhase = undefined;
        if (frame?.stream && zoomStream && !zoomPhase) zoomStream = frame.stream;
        const connected = Boolean(camera.session) || pausedPreview;
        get('status').textContent = lang(key);
        connect.textContent = lang(connected ? 'camera_disconnect' : 'camera_connect');
        resume.hidden = key !== 'camera_captured';
        preview.hidden = !frame;
        get('metrics').textContent = frame ? frame.width + ' × ' + frame.height +
            (frame.fps ? ' · ' + frame.fps.toFixed(1) + ' ' + lang('camera_fps') : '') : '';
        scanControls();
        drawOverlay();
    }
    function stopPreview() {
        ++zoomRequest;
        zoomPhase = zoomTarget = zoomStream = undefined;
        pausedPreview = false;
        camera.stop();
        renderCamera('camera_idle');
    }
    function connectPreview() {
        const currentAdapter = adapter, request = ++zoomRequest;
        zoomTarget = zoomStream = undefined;
        zoomPhase = zoom ? 'connecting' : undefined;
        pausedPreview = false;
        image.hidden = true;
        activeGrid = null;
        try {
            camera.connect(source());
            renderCamera('camera_connecting');
            if (zoom) currentAdapter.getZoom().then(value => {
                if (request !== zoomRequest || signal.aborted || adapter !== currentAdapter) return;
                zoom = cameraZoomState(value);
                scanControls();
            }).catch(() => { /* The published source still provides its capability. */ });
        } catch (error) { renderCamera(error.message); }
    }
    function choices(select, values, active, configurable) {
        select.replaceChildren();
        for (const {id, label} of values || []) select.add(new Option(label, id));
        if (active != null) select.value = active;
        select.parentElement.hidden = !configurable || select.options.length < 2;
    }
    function setAdapter(value) {
        const next = value?.state === 'ready' && value.url ? value : undefined;
        const changed = next?.url !== adapter?.url || next?.cameraId !== adapter?.cameraId ||
            next?.resolutionId !== adapter?.resolutionId ||
            (adapter?.captureState === 'streaming' && next?.captureState !== 'streaming');
        if (changed) {
            const interruptedZoom = Boolean(zoomPhase);
            if (task) cancelScan();
            stopPreview();
            if (interruptedZoom) {
                zoomPhase = 'failed';
                message.textContent = lang('camera_zoom_failed');
            }
        }
        adapter = next;
        if (changed || !zoomPhase) zoom = typeof next?.getZoom === 'function' && typeof next.setZoomRatio === 'function'
            ? cameraZoomState(next.zoom) : null;
        url.parentElement.hidden = Boolean(adapter);
        get('app').hidden = !appMode || Boolean(adapter);
        get('app').textContent = lang('camera_app_unavailable');
        const configurable = typeof adapter?.configure === 'function';
        choices(device, adapter?.cameras, adapter?.cameraId, configurable);
        choices(resolution, adapter?.resolutions, adapter?.resolutionId, configurable);
        scanControls();
    }
    function closeScreen() {
        section.removeAttribute('open');
        stopPreview();
        result = activeGrid = latest = undefined;
        passHistory = [];
        diagnosticRecords = [];
        get('diag-download').disabled = true;
        passProgress = undefined;
        renderPassHistory();
        displayedGeometry = undefined;
        image.hidden = true;
        image.width = image.height = 0;
        for (const canvas of diagnosticCanvases) {
            canvas.width = canvas.height = 0;
            canvas.parentElement.hidden = true;
        }
        get('diag-values').textContent = message.textContent = get('scan-index').textContent = '';
        renderResults();
        scanControls();
        editor.checkpoint();
        editor.leave(stopUnconfirmed);
        stopUnconfirmed = false;
    }
    get('back').addEventListener('click', async () => {
        if (returning || ((result || (task && !task.diagnostic)) && !confirm(lang('camera_scan_discard')))) return;
        returning = true;
        await cancelScan();
        returning = false;
        closeScreen();
    }, {signal});
    for (const [select, key] of [[device, 'cameraId'], [resolution, 'resolutionId']]) {
        select.addEventListener('change', async () => {
            stopPreview();
            try { await adapter.configure({[key]:select.value}); }
            catch (_) { if (!signal.aborted) renderCamera('camera_unavailable'); }
        }, {signal});
    }
    connect.addEventListener('click', () => {
        if (camera.session || pausedPreview) { stopPreview(); return; }
        if (!adapter) save();
        connectPreview();
    }, {signal});
    capture.addEventListener('click', () => camera.capture(), {signal});
    resume.addEventListener('click', () => {
        resume.hidden = true;
        scanControls();
        if (pausedPreview) connectPreview();
        else camera.capture(false);
    }, {signal});
    if (appMode)
        window.addEventListener('mclighting-camera-source', event => setAdapter(event.detail), {signal});
    for (const control of [...layers, get('scan-nx')]) control.addEventListener('input', () => {
        if (control === get('scan-nx') && !task) activeGrid = null;
        drawOverlay();
    }, {signal});
    get('diagnostics').addEventListener('toggle', drawOverlay, {signal});
    get('scan-start').addEventListener('click', () => launch(false), {signal});
    zoomRange.addEventListener('input', () => setZoom(zoomRange.valueAsNumber), {signal});
    for (const [role, direction] of [['zoom-out',-1],['zoom-in',1]]) {
        get(role).addEventListener('click', () => {
            const value = zoomTarget ?? zoom.current;
            const step = Math.min(0.1, (zoom.max - zoom.min) / 10);
            setZoom(Math.max(zoom.min, Math.min(zoom.max, value + direction * step)));
        }, {signal});
    }
    zoomReset.addEventListener('click', () => setZoom(1), {signal});
    get('scan-repeat').addEventListener('click', () => launch(true), {signal});
    get('diag-download').addEventListener('click', () =>
        download_file('ledmap-diagnostics.json', diagnosticRecords), {signal});
    get('diag-start').addEventListener('click', () => {
        const field = get('diag-index');
        if (field.reportValidity()) launch(false, field.valueAsNumber);
    }, {signal});
    for (const role of ['scan-stop','floating-stop'])
        get(role).addEventListener('click', () => { cancelScan(); scanControls(); }, {signal});
    const stopObserver = new IntersectionObserver(([entry]) => {
        stopVisible = entry.intersectionRatio >= 0.99;
        scanControls();
    }, {threshold:[0.99]});
    stopObserver.observe(get('scan-stop'));
    signal.addEventListener('abort', () => stopObserver.disconnect(), {once:true});
    get('scan-apply').addEventListener('click', () => {
        if (task || returning || !result || !editor.available()) return;
        const {grid, points} = result;
        if (points.some(p => p.status !== 'FOUND') && !confirm(lang('camera_scan_confirm_partial'))) return;
        const map = cameraResultMap(grid, points);
        if (editor.apply(get('scan-crop').checked ? LedMap.crop(map) : map)) closeScreen();
        else message.textContent = lang('map_bad_count');
    }, {signal});
    document.addEventListener('visibilitychange', () => {
        if (document.hidden && !section.hidden) { cancelScan(); stopPreview(); }
    }, {signal});
    signal.addEventListener('abort', () => { cancelScan(); stopPreview(); }, {once:true});
    setAdapter();
    get('diag-config').textContent = [
        cameraScanConfig.version, lang('camera_scan_diag_rgb'),
        '#' + cameraScanConfig.illumination.color.toString(16).padStart(6,'0').toUpperCase(),
        '[' + cameraScanConfig.signature.join(', ') + ']',
        lang('camera_scan_diag_brightness') + ' ' + cameraScanConfig.illumination.brightness,
        lang('camera_scan_diag_threshold') + ' ' + cameraScanConfig.threshold,
        'NCC', lang('camera_scan_diag_ambiguity') + ' ' + Math.round(100 * cameraScanConfig.ambiguityRatio) + '%',
        lang('camera_scan_diag_delay') + ' ' + cameraScanConfig.delay + ' ms'
    ].join(' · ');
    renderCamera('camera_idle');
    renderResults();
    return {
        open(count) {
            section.setAttribute('open', '');
            get('diag-index').max = count - 1;
            for (const detail of section.querySelectorAll('details')) detail.open = false;
            if (appMode) window.dispatchEvent(new Event('mclighting-camera-request'));
            else if (source()) connectPreview();
            get('back').focus({preventScroll:true});
        },
        cancelScan, active:() => Boolean(task), started:() => Boolean(task?.started),
        watching:() => !section.hidden && Boolean(camera.session && !camera.session.single),
        unapplied:() => Boolean(result),
        checkpoint:() => {
            if (!result) return null;
            const {w,h,width,height} = result.grid;
            return {grid:{w,h,width,height}, points:result.points};
        },
        restore:value => {
            if (!value) return;
            // A new document must establish a new camera pass before it can retry.
            result = value;
            renderResults();
            scanControls();
        }
    };
}
