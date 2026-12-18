'use strict';

function load() {
    openLedMap();
    return false;
}

function openLedMap() {
    const view = _('ledMapView'), root = _('ledMapEditor');
    const scanView = _('ledMapScanView');
    if (!view.hidden) return;
    const scope = new AbortController(), {signal} = scope, http = new MapHttp(signal);
    root.replaceChildren(_('ledMapTemplate').content.cloneNode(true));
    const get = selector => root.querySelector(selector);
    const input = name => get('[name="' + name + '"]');
    const action = name => get('[data-action="' + name + '"]');
    const output = role => get('[data-role="' + role + '"]');
    const fields = get('fieldset'), dialog = get('dialog');
    for (const el of [...root.querySelectorAll('[data-text]'), ...scanView.querySelectorAll('[data-text]')])
        el.textContent = lang(el.dataset.text);
    for (const el of [...root.querySelectorAll('[data-title]'), ...scanView.querySelectorAll('[data-title]')]) {
        el.title = lang(el.dataset.title); el.setAttribute('aria-label',el.title);
    }
    action('back').setAttribute('aria-label',lang('map_back'));
    _('menuList').hidden = _('logoutSlot').hidden = true;
    view.hidden = false;
    action('back').focus();
    let draft, saved, baseline, count, stored, preview;
    let scanApplied = false;
    let selected = 0, cellIndex, tool = 'select', pickedCell = null, hand = false, lines = true, busy = false;
    let stroke = null;                  /* {erase, last:[x,y], exhaustedShown} */
    const notice = (key, extra = '') => { output('notice').textContent = key ? lang(key) + extra : ''; };
    const identify = new MapIdentify(http, state => {
        if (signal.aborted) return;
        const key = !state ? 'map_identify_unknown' : 'map_identify_' + state.state;
        const confirmed = state?.state === 'selected' && state.output_valid;
        output('identify').textContent = lang(key) + (confirmed ? ' · ' + (state.index + 1) : '');
        output('identify-bar').hidden = false;
        output('identify-bar').dataset.state = state?.state || 'unknown';
        action('identify').setAttribute('aria-pressed',String(identify.enabled));
        action('blackout').hidden = !identify.enabled;
        canvas.identified = confirmed ? state.index : -1;
        canvas.draw();
    }, error => {
        notice(error.status === 403 ? 'map_session' : 'map_identify_error');
        showMessage('disconnected');
    });
    const canvas = new MapCanvas(get('canvas'),signal,{
        begin,
        cell,
        end,
        cancel,
        handOn:() => hand,
        selecting:() => tool === 'select',
        pick:target => {
            if (busy || !draft || !count || preview) return;
            if (String(pickedCell) !== String(target)) cellIndex = undefined;
            pickedCell = target;
            const first = draft.indicesAt(...target)[0];
            if (first !== undefined) select(cellIndex ?? first);
            render();
        },
        zoomChanged:updateZoom,
        eraseTool:() => tool === 'eraser',
        linesOn:() => lines,
        hoverErase:() => stroke ? stroke.erase : tool === 'eraser',
        nextNumber:() => tool === 'pencil' && !preview && draft && !draft.exhausted ? draft.cursor : null,
    });
    const changed = () => !!draft && !LedMap.same(LedMap.encode(draft.map()),baseline);
    const confirmReplace = () => !changed() || confirm(lang('map_replace_question'));

    function langKeyForNumber() { return draft.points.every(Boolean) ? 'map_all_assigned' : 'map_choose_number'; }
    function readouts() {
        if (!draft) return;
        output('assigned').textContent = lang('map_assigned') + ': ' + draft.points.filter(Boolean).length + ' / ' + count;
        const next = input('next');
        if (document.activeElement !== next) next.value = draft.exhausted ? '' : draft.cursor;
        output('number-state').hidden = !draft.exhausted;
        if (draft.exhausted) output('number-state').textContent = lang(langKeyForNumber());
        if (preview) return;
        input('width').value = draft.width; input('height').value = draft.height;
    }
    let editorScroll = 0, storageKey, storageValue;
    const scan = bindMapCamera(scanView, signal, {
        available:() => !busy && Boolean(draft && count) && !stroke,
        lock:locked => { busy = locked; if (!signal.aborted) render(); },
        prepare:deviceCount => {
            if (deviceCount !== count) throw new Error('map_bad_count');
            return identify.stop();
        },
        checkpoint,
        apply:map => {
            if (map.points.length !== count) return false;
            draft.applyGenerate(map);
            scanApplied = true;
            preview = null;
            notice('');
            render();
            return true;
        },
        leave:stopUnconfirmed => {
            scanView.hidden = true;
            root.hidden = false;
            if (stopUnconfirmed) notice('camera_scan_stop_unknown');
            render();
            window.scrollTo(0, editorScroll);
            action('scan-open').focus({preventScroll:true});
        }
    });
    webSession.work(scan.active, scan.watching);
    async function findCheckpoint() {
        if (storageKey) return;
        try {
            const {id} = JSON.parse(await apiRequest('discovery.json', {timeout:2000, signal}));
            if (typeof id === 'string' && /^mclighting-[0-9a-f]{12}$/.test(id))
                storageKey = 'mclighting.ledmap.recovery.' + id;
        } catch (_) { /* Keep the editor usable without local recovery storage. */ }
    }

    function checkpoint() {
        if (!storageKey || !draft) return;
        try {
            const results = scan.checkpoint();
            const next = changed() || results ? JSON.stringify({
                draft:changed() ? draft.snapshot() : null, scanApplied, results
            }) : null;
            if (next === storageValue) return;
            if (next === null) localStorage.removeItem(storageKey);
            else localStorage.setItem(storageKey, next);
            storageValue = next;
        } catch (_) { /* The in-memory draft remains usable. */ }
    }

    function restoreCheckpoint() {
        if (!storageKey) return false;
        try {
            const saved = JSON.parse(localStorage.getItem(storageKey));
            if (!saved) return false;
            const map = saved.draft;
            const results = saved.results;
            if (map && map.points.length === count) {
                LedMap.encode(map);
                draft = MapDraft.from(map);
                if (LedMap.integer(map.cursor, 1, count + 1)) draft.setCursor(map.cursor);
                scanApplied = Boolean(saved.scanApplied);
            }
            if (results?.points?.length === count && LedMap.dimensions(results.grid?.width, results.grid?.height) &&
                results.points.every((point, index) => point.index === index &&
                    ['FOUND','NOT_FOUND','PENDING','AMBIGUOUS'].includes(point.status) &&
                    (point.status !== 'FOUND' || (Array.isArray(point.grid) && point.grid.length === 2 &&
                        point.grid.every(Number.isFinite)))))
                scan.restore(results);
            return changed() || scan.unapplied();
        } catch (_) { return false; }
    }
    function render() {
        fields.disabled = busy || !draft || !count;
        for (const el of root.querySelectorAll('[data-needs-map]')) el.disabled = busy || !draft || !count;
        for (const el of root.querySelectorAll('[data-tool]')) el.setAttribute('aria-pressed',String(el.dataset.tool === tool));
        action('lines').setAttribute('aria-pressed',String(lines));
        action('undo').disabled = busy || !!preview || !draft?.canUndo();
        action('redo').disabled = busy || !!preview || !draft?.canRedo();
        action('crop').disabled = busy || !!preview || !draft?.points.some(Boolean);
        action('delete').disabled = busy || !count || stored !== 'present';
        action('read').disabled = busy;
        action('back').disabled = action('cancel').disabled = busy;
        canvas.map = preview || draft;
        if (pickedCell && (!draft || pickedCell[0] >= draft.width || pickedCell[1] >= draft.height)) pickedCell = null;
        canvas.pickedCell = !preview ? pickedCell : null;
        updateZoom(canvas.zoom);
        renderCell();
        canvas.draw();
        const dirty = changed();
        output('draft').textContent = dirty ? lang('map_dirty') : '';
        output('draft').hidden = !dirty;
        checkpoint();
        if (dirty || !scanView.hidden) addEventListener('beforeunload', guardNavigation, {signal});
        else removeEventListener('beforeunload', guardNavigation);
        if (!draft) return;
        readouts();
    }
    function updateZoom(zoom) {
        output('zoom').textContent = Math.round(zoom * 100) + '%';
        action('zoom-out').disabled = zoom <= .5;
        action('zoom-in').disabled = zoom >= 8;
    }
    function renderCell() {
        output('cell').hidden = !pickedCell;
        if (!pickedCell) {
            output('cell-position').textContent = lang('map_pick_cell');
            return;
        }
        const [x,y] = pickedCell;
        output('cell-position').textContent = lang('map_cell_position')
            .replace('{column}',x + 1).replace('{row}',y + 1);
        const assigned = draft.indicesAt(x,y);
        const free = draft.points.flatMap((point,i) => point ? [] : [i]);
        if (!assigned.includes(cellIndex)) cellIndex = assigned[0];
        const list = output('cell-assigned');
        const key = assigned.join(',');
        if (list.dataset.indices !== key) {
            list.dataset.indices = key;
            list.replaceChildren(...assigned.map(index => {
                const button = element('button','№' + (index + 1));
                button.type = 'button';
                button.dataset.cellIndex = index;
                return button;
            }));
            if (!assigned.length) list.textContent = lang('map_empty_cell');
        }
        for (const button of list.children) {
            button.setAttribute('aria-pressed',String(Number(button.dataset.cellIndex) === cellIndex));
            button.disabled = !!preview;
        }
        const field = input('cellFree');
        const freeKey = free.join(',');
        if (field.dataset.indices !== freeKey) {
            field.dataset.indices = freeKey;
            const value = field.value;
            field.replaceChildren(...free.map(index => new Option('№' + (index + 1),index)));
            if (value !== '' && free.includes(Number(value))) field.value = value;
            if (!free.length) field.add(new Option(lang('map_all_assigned'),''));
        }
        field.disabled = action('cell-add').disabled = !!preview || !free.length;
        action('cell-find').disabled = action('cell-remove').disabled = !!preview || !assigned.length;
    }
    function select(index) {
        selected = index;
        identify.select(index);
    }
    function touch(x,y) {
        const result = draft.touchCell(x,y,stroke.erase);
        if (!result) return;
        if (result.assigned !== undefined) {
            select(result.assigned);
            readouts();
        } else if (result.exhausted && !stroke.exhaustedShown) {
            stroke.exhaustedShown = true;
            notice(langKeyForNumber());
        }
    }
    function begin(cell,erase) {
        if (busy || !draft || !count || preview) return false;
        if (!erase && draft.exhausted) {
            notice(langKeyForNumber());
            return false;
        }
        stroke = {erase, last:cell, exhaustedShown:false};
        draft.beginStroke();
        touch(cell[0],cell[1]);
        return true;
    }
    function cell(target) {
        if (!stroke || !draft) return;
        if (stroke.last[0] === target[0] && stroke.last[1] === target[1]) return;
        lineCells(stroke.last[0],stroke.last[1],target[0],target[1],(x,y) => touch(x,y));
        stroke.last = target;
        canvas.draw();
    }
    function end() {
        if (!stroke) return;
        stroke = null;
        draft.endStroke();
        render();
    }
    function cancel() {
        if (!stroke) return;
        stroke = null;
        draft.cancelStroke();
        render();
    }
    async function run(operation) {
        if (busy || signal.aborted) return false;
        busy = true; render();
        try { return await operation(); }
        catch (error) {
            await identify.stop();
            if (error.status || !String(error.message).startsWith('map_')) showMessage('disconnected');
            notice(error.status === 403 ? 'map_session' : String(error.message).startsWith('map_') ? error.message : 'map_read_error');
            return false;
        } finally { busy = false; if (!signal.aborted) render(); }
    }
    async function read(recover = false) {
        if (recover) await findCheckpoint();
        const state = await http.status();
        if (!LedMap.integer(state.device_count,1,LedMap.max)) {
            count = undefined;
            throw new Error('map_bad_count');
        }
        if (draft && draft.count !== state.device_count) count = undefined;
        const info = await http.info();
        if (!['present','absent'].includes(info.stored) || typeof info.loaded !== 'boolean') throw new Error('map_read_error');
        const binary = info.loaded ? await http.binary() : null;
        const loaded = binary ? LedMap.decode(binary) : null;
        const valid = loaded?.points.length === state.device_count;
        count = state.device_count;
        stored = info.stored; saved = binary;
        draft = valid ? MapDraft.from(loaded) : MapDraft.empty(count);
        scanApplied = false;
        baseline = LedMap.encode(draft.map());
        selected = 0; pickedCell = null; cellIndex = undefined; preview = null;
        input('genWidth').value = Math.min(count,16);
        input('genHeight').value = Math.ceil(count / Math.min(count,16));
        showMessage('connected');
        notice(recover && restoreCheckpoint() ? 'web_session_map_recovered' :
            valid ? 'map_loaded' : stored === 'absent' ? 'map_absent' : 'map_incompatible');
    }
    async function saveMap() {
        if (!draft || !count || !await identify.stop()) return false;
        if (stored === 'present' && (!saved || saved[2] + 256 * saved[3] !== count) && !confirm(lang('map_overwrite'))) return false;
        const data = LedMap.encode(draft.map());
        try {
            const state = await http.status();
            if (state.device_count !== count) {
                count = undefined;
                throw new Error('map_bad_count');
            }
            try {
                if ((await http.store(data)).ok !== true) throw new Error('map_write_unknown');
            } catch (error) {
                let same = false;
                if (error.status !== 403) {
                    try { same = LedMap.same(data,await http.binary()); } catch (_) { /* No confirmation. */ }
                }
                if (same) { stored = 'present'; saved = data; }
                else showMessage('disconnected');
                notice(error.status === 403 ? 'map_session' : same ? 'map_write_matches' : 'map_write_unknown');
                return false;
            }
            stored = 'present'; saved = baseline = data;
            showMessage('connected'); notice('map_saved');
            return true;
        } catch (error) {
            notice(error.status === 403 ? 'map_session' : error.message === 'map_bad_count' ? error.message : 'map_write_unknown');
            showMessage('disconnected');
            return false;
        }
    }
    async function close() {
        await scan.cancelScan();
        busy = true; render();
        await identify.stop();
        if (storageKey) {
            try { localStorage.removeItem(storageKey); } catch (_) { /* Optional storage. */ }
        }
        scope.abort();
        redirect('settings.html');
    }
    function leave() {
        if (!changed()) { close(); return; }
        action('leave-save').hidden = scanApplied;
        if (typeof dialog.showModal === 'function') dialog.showModal();
        else if (confirm(lang('map_leave_question'))) close();
    }
    function updateOrders() {
        const orders = {rect:['row','row_snake','column','column_snake'],line:['right','left','down','up'],circle:['cw','ccw']};
        input('order').replaceChildren(...orders[input('shape').value].map(value => {
            const option = element('option',lang('map_' + value)); option.value = value;
            return option;
        }));
        input('order').value = input('shape').value === 'rect' ? 'row_snake' : orders[input('shape').value][0];
    }
    function generator() { return LedMap.generate(count,input('genWidth').valueAsNumber,input('genHeight').valueAsNumber,input('shape').value,input('order').value); }
    function startIdentify() {
        output('identify-bar').hidden = false;
        output('identify').textContent = lang('map_identify_pending');
        action('identify').setAttribute('aria-pressed','true');
        identify.start(selected);
    }
    const handlers = {
        'cell-find':() => {
            selected = cellIndex;
            if (identify.enabled) identify.select(selected);
            else startIdentify();
        },
        'cell-remove':() => {
            draft.removeAssignment(cellIndex);
            render();
        },
        'cell-add':() => {
            draft.beginStroke();
            draft.setCursor(Number(input('cellFree').value) + 1);
            const result = draft.touchCell(...pickedCell, false);
            draft.endStroke();
            if (result?.assigned !== undefined) { cellIndex = result.assigned; select(cellIndex); }
            render();
        },
        back:leave, cancel:() => { if (!changed() || confirm(lang('map_discard_question'))) close(); },
        'leave-save':async () => { if (!scanApplied) { dialog.close(); if (await run(saveMap)) await close(); } },
        'leave-discard':() => { dialog.close(); close(); }, 'leave-cancel':() => dialog.close(),
        save:async () => { if (await run(saveMap)) scanApplied = false; },
        'scan-open':() => {
            if (!draft || !count || stroke) return;
            editorScroll = window.scrollY;
            root.hidden = true;
            scanView.hidden = false;
            addEventListener('beforeunload', guardNavigation, {signal});
            window.scrollTo(0, 0);
            scan.open(count);
        },
        read:() => { if (confirmReplace()) run(async () => { await identify.stop(); await read(); }); },
        new:() => { if (confirmReplace()) { draft.applyNew(); preview = null; render(); } },
        clear:() => { if (confirmReplace() && confirm(lang('map_clear_question'))) { draft.applyClear(); preview = null; render(); } },
        delete:() => {
            if (!confirm(lang('map_delete_question'))) return;
            run(async () => {
                if (!await identify.stop()) return;
                if ((await http.remove()).ok !== true) throw new Error('map_delete_unknown');
                stored = 'absent'; saved = null;
                notice('map_deleted');
            });
        },
        undo:() => { if (!preview && draft?.undo()) render(); },
        redo:() => { if (!preview && draft?.redo()) render(); },
        lines:() => { lines = !lines; render(); },
        identify:() => {
            if (identify.enabled) { identify.stop(); action('identify').setAttribute('aria-pressed','false'); }
            else startIdentify();
        },
        blackout:() => identify.blackout(),
        'zoom-in':() => canvas.setZoom(canvas.zoom * 1.25),
        'zoom-out':() => canvas.setZoom(canvas.zoom / 1.25),
        fit:() => canvas.fit(),
        crop:() => {
            if (stroke || preview || !draft?.applyCrop()) return;
            pickedCell = null;
            cellIndex = undefined;
            render();
            canvas.fit();
        },
        hand:() => {
            hand = !hand;
            action('hand').setAttribute('aria-pressed',String(hand));
            canvas.canvas.classList.toggle('map-hand',hand);
            canvas.draw();
        },
        full:() => {
            const expanded = root.classList.toggle('map-expanded');
            action('full').setAttribute('aria-pressed',String(expanded)); canvas.draw();
        },
        preview:() => { preview = preview ? null : generator(); notice(preview ? 'map_preview' : ''); render(); },
        generate:() => {
            const candidate = generator();
            if ((changed() || draft.points.some(Boolean)) && !LedMap.same(LedMap.encode(draft.map()),LedMap.encode(candidate)) && !confirm(lang('map_replace_question'))) return;
            draft.applyGenerate(candidate); preview = null; notice(''); render();
        },
        import:() => input('import').click(),
        export:() => download_file('ledmap.json', LedMap.toJson(draft.map())),
    };
    root.addEventListener('click', event => {
        const button = event.target.closest('button');
        if (!button || busy) return;
        if (button.dataset.cellIndex !== undefined) {
            cellIndex = Number(button.dataset.cellIndex);
            select(cellIndex);
            renderCell();
            return;
        }
        if (button.dataset.tool) {
            if (hand) handlers.hand();
            tool = button.dataset.tool;
            if (tool === 'pencil' && draft) draft.setCursor(draft.derivedCursor());
            preview = null;
            render();
        }
        try { handlers[button.dataset.action]?.(); }
        catch (error) { notice(error.message); }
    },{signal});
    root.addEventListener('change', event => {
        const {name,value,valueAsNumber} = event.target;
        if (name === 'next' && draft) { draft.setCursor(valueAsNumber || 1); render(); }
        if (name === 'shape') updateOrders();
        if (['shape','order','genWidth','genHeight'].includes(name) && preview) {
            try { preview = generator(); notice('map_preview'); }
            catch (error) { preview = null; notice(error.message); }
            render();
        }
        if ((name === 'width' || name === 'height') && draft) {
            if (LedMap.integer(valueAsNumber,1,256) && draft.points.every(p => !p || p[name === 'width' ? 0 : 1] < valueAsNumber)) {
                const width = name === 'width' ? valueAsNumber : draft.width;
                const height = name === 'height' ? valueAsNumber : draft.height;
                draft.applyResize(width, height);
                preview = null; notice('');
            } else notice('map_resize_error');
            render();
        }
    },{signal});
    root.addEventListener('keydown', event => {
        if (!(event.ctrlKey || event.metaKey) || preview) return;
        const target = event.target;
        if (target instanceof HTMLInputElement || target instanceof HTMLTextAreaElement || target instanceof HTMLSelectElement) return;
        if (event.code === 'KeyZ') { event.preventDefault(); event.shiftKey ? handlers.redo() : handlers.undo(); }
        if (event.code === 'KeyY') { event.preventDefault(); handlers.redo(); }
    },{signal});
    input('import').addEventListener('change', () => {
        const file = input('import').files[0]; input('import').value = '';
        if (!file || !draft || !count) return;
        run(async () => {
            let text, imported;
            try { text = await file.text(); }
            catch (_) { notice('map_file_read'); return; }
            try { imported = LedMap.fromJson(text); }
            catch (error) {
                notice(error.message, error.index === undefined ? '' : ' ' + error.index);
                return;
            }
            if (imported.points.length !== count) { notice('map_import_count'); return; }
            if ((changed() || draft.points.some(Boolean)) && !confirm(lang('map_replace_question'))) return;
            draft.applyGenerate(imported);
            preview = null; notice('map_import_ready');
        });
    },{signal});
    function guardNavigation(event) {
        if (!changed() && !scan.unapplied() && !scan.active()) return;
        event.preventDefault();
        event.returnValue = '';
    }
    addEventListener('mclighting-session-restored', () => {
        if (!draft) run(() => read(true));
    }, {signal});
    addEventListener('pageshow', event => { if (event.persisted) webSession.check(true); }, {signal});
    addEventListener('pagehide', event => {
        scan.cancelScan();
        if (identify.touched || scan.started()) navigator.sendBeacon?.('ledidentify/stop');
        checkpoint();
        if (!event.persisted) scope.abort();
    },{signal});
    addEventListener('offline', () => {
        scan.cancelScan();
        if (identify.touched) identify.stop();
        showMessage('disconnected');
    },{signal});
    updateOrders();
    run(() => read(true));
}
