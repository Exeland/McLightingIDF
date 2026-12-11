'use strict';

class CameraSource {
    constructor(canvas, update) {
        this.canvas = canvas;
        this.update = update;
    }

    connect(address) {
        let url;
        try { url = new URL(address); } catch (_) { throw new Error('camera_unconfigured'); }
        if (!['http:', 'https:'].includes(url.protocol) || url.username || url.password)
            throw new Error('camera_unconfigured');
        this.stop();
        this.session = {url, controller: new AbortController()};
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
        const timeout = setTimeout(() => { timedOut = true; cancel(); }, 8000);
        try {
            const response = await fetch(session.url, {
                mode:'cors', credentials:'omit', cache:'no-store', signal:controller.signal
            }).catch(error => {
                if (error instanceof TypeError) throw new Error('camera_network');
                throw error;
            });
            if (!response.ok) throw new Error(response.status === 503 ? 'camera_unavailable' : 'camera_receive');
            const jpeg = await readCameraJpeg(response);
            try { bitmap = await createImageBitmap(jpeg); }
            catch (_) { throw new Error('camera_format'); }
            if (this.session !== session) return;
            if (timedOut) throw new Error('camera_timeout');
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
            this.update(session.single ? 'camera_captured' : 'camera_ready', {width:canvas.width, height:canvas.height, fps});
            if (!session.single) session.timer = setTimeout(() => this.read(session), 100);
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

function bindMapCamera(section, signal, editor) {
    const get = name => section.querySelector('[data-camera-role="' + name + '"]');
    const url = get('url'), device = get('device'), resolution = get('resolution');
    const connect = get('connect'), capture = get('capture'), resume = get('resume');
    const preview = get('preview'), image = get('scan-image'), markers = get('scan-markers');
    const context = image.getContext('2d', {willReadFrequently:true});
    const overlay = markers.getContext('2d');
    const message = get('scan-status'), settings = get('scan-settings');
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
    let returning = false, pausedPreview = false, stopVisible = true, stopUnconfirmed = false;
    let displayedGeometry;
    const source = () => adapter?.url || url.value.trim();
    const cancelScan = () => { task?.controller.abort(); return task?.done; };
    const controls = [device, resolution, url, connect, capture, resume, get('diag-index')];
    const diagnosticCanvases = ['background','current','delta'].map(role => get('diag-' + role));
    try { url.value = localStorage.getItem(storageKey) || ''; } catch (_) { /* Optional storage. */ }
    const save = () => {
        try { localStorage.setItem(storageKey, url.value.trim()); } catch (_) { /* Optional storage. */ }
    };
    url.addEventListener('change', save, {signal});

    function scanControls() {
        const locked = Boolean(task) || returning;
        get('scan-start').disabled = get('diag-start').disabled = locked;
        get('scan-stop').disabled = !task || task.controller.signal.aborted;
        get('floating-stop').hidden = stopVisible || get('scan-stop').disabled;
        get('scan-repeat').disabled = locked || !result || result.points.every(p => p.status === 'FOUND');
        get('scan-apply').disabled = locked || !result;
        get('scan-crop').disabled = locked;
        settings.disabled = locked;
        for (const control of controls) control.disabled = locked;
        capture.hidden = !resume.hidden;
        if (!locked) {
            capture.disabled = !camera.session;
            url.disabled = Boolean(camera.session) || pausedPreview;
        }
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
        get('grid-size').textContent = grid ? grid.width + ' × ' + grid.height : '';
        overlay.clearRect(0, 0, w, h);
        if (grid && layers[0].checked) {
            overlay.strokeStyle = 'rgba(255,255,255,.35)';
            overlay.lineWidth = Math.max(1, w / 650);
            overlay.beginPath();
            for (let x = 1; x < grid.width; x++) {
                const px = grid.xEdge(x);
                overlay.moveTo(px, 0); overlay.lineTo(px, h);
            }
            for (let y = 1; y < grid.height; y++) {
                const py = grid.yEdge(y);
                overlay.moveTo(0, py); overlay.lineTo(w, py);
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
            const [x,y] = point.image;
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
            const [x,y] = point;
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
        get('scan-progress').max = points.length || 1;
        get('scan-progress').value = processed;
        get('scan-count').textContent = processed + ' / ' + points.length;
        get('scan-stats').textContent = statusKeys.map(key =>
            lang('camera_scan_short_' + key.toLowerCase()) + ' ' + groups.get(key).length).join(' · ');
        for (const [key, {summary, indices}] of lists) {
            const values = groups.get(key);
            summary.textContent = lang('camera_scan_' + key.toLowerCase()) + ' · ' + values.length;
            indices.textContent = values.join(', ') || '—';
        }
        drawOverlay();
    }

    function showDiagnostic(point, grid) {
        const canvas = diagnosticCanvases[2];
        canvas.width = grid.width;
        canvas.height = grid.height;
        const ctx = canvas.getContext('2d');
        const rgba = ctx.createImageData(grid.width, grid.height);
        for (let i = 0; i < grid.delta.length; i++) {
            const offset = i * 4;
            rgba.data[offset] = rgba.data[offset + 1] = rgba.data[offset + 2] =
                point.maximum ? 255 * grid.delta[i] / point.maximum : 0;
            rgba.data[offset + 3] = 255;
        }
        ctx.putImageData(rgba, 0, 0);
        canvas.parentElement.hidden = false;
        const location = xy => xy ? '(' + xy.map(n => n.toFixed(1)).join(', ') + ')' : '—';
        get('diag-values').textContent = [
            'LED ' + point.index,
            lang('camera_scan_main_peak') + ' ' + point.maximum.toFixed(1) + ' ' + location(point.main),
            lang('camera_scan_second_peak') + ' ' + point.secondValue.toFixed(1) + ' ' + location(point.second),
            lang('camera_scan_ratio') + ' ' + (point.maximum ? (100 * point.secondValue / point.maximum).toFixed(1) + '%' : '—'),
            lang('camera_scan_' + point.status.toLowerCase())
        ].join(' · ');
    }

    function launch(repeat, diagnosticIndex) {
        if (task || returning || !editor.available()) return;
        const diagnostic = diagnosticIndex !== undefined;
        if (repeat && !confirm(lang('camera_scan_confirm_position'))) return;
        if (!diagnostic && !repeat && result && !confirm(lang('camera_scan_replace'))) return;
        if (![...settings.querySelectorAll('input')].every(field => field.reportValidity())) return;
        const options = {nx:get('scan-nx').valueAsNumber, delay:get('scan-delay').valueAsNumber,
            threshold:get('scan-threshold').valueAsNumber, algorithm:get('scan-algorithm').value};
        const controller = new AbortController();
        task = {controller, diagnostic};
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
                await scanCamera({
                    http:new MapHttp(), camera:fresh, signal:controller.signal, settings:options, diagnosticIndex,
                    prepare:async (count, grid) => {
                        geometry = JSON.stringify([fresh.url.href, fresh.stream, grid.w, grid.h,
                            grid.width, grid.height, count]);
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
                        return result?.points;
                    },
                    framePixels:(bitmap, action) => {
                        if (image.width !== bitmap.width || image.height !== bitmap.height) {
                            image.width = bitmap.width;
                            image.height = bitmap.height;
                        }
                        context.drawImage(bitmap, 0, 0);
                        displayedGeometry = geometry;
                        image.hidden = false;
                        preview.hidden = true;
                        get('status').textContent = lang('camera_ready');
                        const thumb = diagnosticCanvases[action === 'blackout' ? 0 : 1];
                        const scale = Math.min(1, 960 / Math.max(bitmap.width, bitmap.height));
                        const width = Math.max(1, Math.round(bitmap.width * scale));
                        const height = Math.max(1, Math.round(bitmap.height * scale));
                        if (thumb.width !== width || thumb.height !== height) {
                            thumb.width = width;
                            thumb.height = height;
                        }
                        thumb.getContext('2d').drawImage(bitmap, 0, 0, width, height);
                        thumb.parentElement.hidden = false;
                        drawOverlay();
                        return context.getImageData(0, 0, bitmap.width, bitmap.height).data;
                    },
                    selecting:index => {
                        get('scan-index').textContent = 'LED ' + index;
                    },
                    update:(point, grid) => {
                        latest = point;
                        showDiagnostic(point, grid);
                        renderResults();
                    },
                    starting:() => { task.started = true; stopUnconfirmed = false; },
                    stopping:() => { stopFailed = true; }
                });
            } catch (error) {
                key = controller.signal.aborted ? 'camera_scan_cancelled'
                    : /^(camera|map)_/.test(error.message) ? error.message : 'camera_scan_failed';
            } finally {
                task = undefined;
                stopUnconfirmed ||= stopFailed;
                const found = result?.points.filter(p => p.status === 'FOUND').length;
                if (key === 'camera_scan_done' && found !== result.points.length) key = 'camera_scan_incomplete';
                message.textContent = lang(key) + (stopUnconfirmed ? ' · ' + lang('camera_scan_stop_unknown') : '');
                resume.hidden = !pausedPreview;
                editor.lock(false);
                scanControls();
            }
        })();
    }

    function renderCamera(key, frame) {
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
        pausedPreview = false;
        camera.stop();
        renderCamera('camera_idle');
    }
    function connectPreview() {
        pausedPreview = false;
        image.hidden = true;
        activeGrid = null;
        try {
            camera.connect(source());
            renderCamera('camera_connecting');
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
            if (task) cancelScan();
            stopPreview();
        }
        adapter = next;
        url.parentElement.hidden = Boolean(adapter);
        get('app').hidden = !appMode || Boolean(adapter);
        get('app').textContent = lang('camera_app_unavailable');
        const configurable = typeof adapter?.configure === 'function';
        choices(device, adapter?.cameras, adapter?.cameraId, configurable);
        choices(resolution, adapter?.resolutions, adapter?.resolutionId, configurable);
    }
    function closeScreen() {
        section.removeAttribute('open');
        stopPreview();
        result = activeGrid = latest = undefined;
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
    get('scan-repeat').addEventListener('click', () => launch(true), {signal});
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
        unapplied:() => Boolean(result)
    };
}
