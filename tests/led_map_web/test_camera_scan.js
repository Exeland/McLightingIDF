'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const {LedMap, MapDraft} = require('../../web_interface/js/ledmap_model');
const {CameraGrid, FreshCamera, cameraResultMap, scanCamera} = require('../../web_interface/js/ledmap_scan');

const pixels = (...spots) => {
    const data = new Uint8ClampedArray(8 * 8 * 4);
    for (const [x,y,value] of spots) data.fill(value, (y * 8 + x) * 4, (y * 8 + x) * 4 + 3);
    return data;
};

async function checkZoomPreview() {
    const scripts = ['ledmap_registration.js', 'ledmap_scan.js', 'ledmap_camera.js'].map(file =>
        fs.readFileSync(require.resolve('../../web_interface/js/' + file), 'utf8'));
    let responses = 0, decoded = 0, drawn = 0;
    const context = vm.createContext({
        LedMap, URL, AbortController, Blob, performance, Response, clearTimeout,
        setTimeout:(callback, ms) => setTimeout(callback, ms === 100 ? 0 : ms),
        fetch:async () => new Response(Uint8Array.of(255,216,255), {
            headers:{'Content-Type':'image/jpeg', 'X-Camera-Stream-Id':++responses === 1 ? 'before' : 'after'}
        }),
        createImageBitmap:async () => {
            decoded++;
            return {width:8, height:8, close() {}};
        }
    });
    const {CameraSource, cameraZoomState} = vm.runInContext(scripts.join('\n') + '\n({CameraSource, cameraZoomState})', context);
    assert.equal(cameraZoomState({supported:false}), null);
    assert.equal(cameraZoomState({supported:true, available:true, min:0.6, max:8, current:2}).min, 0.6);
    const canvas = {getContext:() => ({drawImage:() => drawn++, getImageData() {}})};
    await new Promise((resolve, reject) => {
        const camera = new CameraSource(canvas, (key, frame) => {
            camera.stop(false);
            if (key !== 'camera_ready') { reject(new Error(key)); return; }
            assert.equal(frame.stream, 'after');
            resolve();
        });
        camera.connect('https://appassets.androidplatform.net/camera/snapshot/token', 'after');
    });
    assert.equal(responses, 2);
    assert.equal(decoded, 1);
    assert.equal(drawn, 1);
}

async function main() {
    const grid = new CameraGrid(8, 8, 8);
    grid.sample(pixels(), grid.background);
    assert.equal(grid.detect(pixels(), 20).status, 'NOT_FOUND');
    assert.deepEqual(grid.detect(pixels([0,0,100]), 20).grid, [0,0]);
    assert.deepEqual(grid.detect(pixels([7,7,100]), 20).image, [7,7]);
    const plateau = [[0,0,100], [1,0,100], [2,0,100], [3,0,100]];
    for (const algorithm of ['global','ambiguity']) {
        assert.equal(grid.detect(pixels(), 20, algorithm).status, 'NOT_FOUND');
        assert.equal(grid.detect(pixels([3,3,100]), 20, algorithm).status, 'FOUND');
        assert.deepEqual(grid.detect(pixels([2,0,100], [3,0,50], [4,0,25]), 20, algorithm).image, [7 / 3, 0]);
        assert.equal(grid.detect(pixels(...plateau), 20, algorithm).status, 'FOUND');
        const split = grid.detect(pixels(...plateau, [5,0,90]), 20, algorithm, true);
        assert.deepEqual(split.second, [5,0]);
        assert.equal(split.secondValue, 90);
        assert.equal(split.status, algorithm === 'global' ? 'FOUND' : 'AMBIGUOUS');
        assert.equal(grid.detect(pixels([0,0,100], [7,7,80]), 20, algorithm).status,
            algorithm === 'global' ? 'FOUND' : 'AMBIGUOUS');
    }
    const odd = new CameraGrid(101, 151, 60);
    assert.equal(odd.xEdge(odd.width), 101);
    assert.equal(odd.yEdge(odd.height), 151);
    for (let x = 0; x < odd.width; x++) assert(odd.xEdge(x + 1) > odd.xEdge(x));
    for (let y = 0; y < odd.height; y++) assert(odd.yEdge(y + 1) > odd.yEdge(y));
    const edge = new Uint8ClampedArray(101 * 151 * 4);
    edge.fill(240, edge.length - 4, edge.length - 1);
    const last = odd.detect(edge, 1);
    assert.deepEqual(last.main, odd.cellCenter(odd.width * odd.height - 1));
    assert.deepEqual(cameraResultMap(odd, [last]).points, [[odd.width - 1, odd.height - 1]]);
    const draft = MapDraft.empty(3);
    draft.applyGenerate(cameraResultMap(grid, [
        grid.detect(pixels([0,0,100]), 20), {status:'PENDING'}, grid.detect(pixels([0,0,100]), 20)
    ]));
    assert.deepEqual(draft.indicesAt(0,0), [0,2]);
    draft.undo();
    assert.deepEqual(draft.points, [null,null,null]);
    const detected = grid.detect(pixels([4,3,100]), 20);
    const scanMap = cameraResultMap(grid, [{status:'PENDING'}, detected, detected]);
    draft.applyGenerate(LedMap.crop(scanMap));
    assert.deepEqual(draft.map(), {width:1, height:1, points:[null,[0,0],[0,0]]});
    assert.deepEqual(detected.grid, [4,3]);
    assert.deepEqual(detected.image, [4,3]);
    assert.deepEqual([grid.width, grid.height], [8,8]);
    assert.deepEqual(scanMap, {width:8, height:8, points:[null,[4,3],[4,3]]});
    assert.equal(draft.undo(), true);
    assert.deepEqual(draft.points, [null,null,null]);
    assert.equal(draft.canUndo(), false);

    const address = 'https://appassets.androidplatform.net/camera/snapshot/token';
    const controller = new AbortController();
    let response, bitmapWidth = 8, closed = 0;
    global.fetch = async url => {
        assert.equal(url.href, address + '?fresh=1');
        return response;
    };
    global.createImageBitmap = async () => ({width:bitmapWidth, height:8, close:() => closed++});
    const jpeg = (frame, stream = 'stream') => new Response(Uint8Array.of(255,216,255), {
        headers:{'Content-Type':'image/jpeg', 'X-Camera-Stream-Id':stream, 'X-Camera-Frame-Id':frame}
    });
    const fresh = new FreshCamera(address);
    assert.throws(() => new FreshCamera('https://camera.example/snapshot'), /501/);
    for (const status of [403,409,501,503,504]) {
        response = new Response(null, {status});
        await assert.rejects(fresh.read(controller.signal), new RegExp(String(status)));
    }
    response = new Response(null);
    await assert.rejects(fresh.read(controller.signal), /camera_contract/);
    response = jpeg('9007199254740992');
    (await fresh.read(controller.signal)).close();
    for (const id of ['9007199254740992', '9007199254740991']) {
        response = jpeg(id);
        await assert.rejects(fresh.read(controller.signal), /camera_contract/);
    }
    response = jpeg('9007199254740993');
    (await fresh.read(controller.signal)).close();
    response = jpeg('9007199254740993');
    await assert.rejects(new FreshCamera(address, fresh.lastFrames).read(controller.signal), /camera_contract/);
    response = jpeg('9007199254740994', 'other');
    await assert.rejects(fresh.read(controller.signal), /409/);
    bitmapWidth = 9;
    response = jpeg('9007199254740994');
    await assert.rejects(fresh.read(controller.signal), /camera_geometry_changed/);
    assert.equal(closed, 3);
    let finishFetch;
    global.fetch = () => new Promise(resolve => { finishFetch = resolve; });
    const pending = fresh.read(controller.signal);
    await Promise.resolve();
    await assert.rejects(new FreshCamera(address).read(controller.signal), /503/);
    finishFetch(jpeg('9007199254740995', 'other'));
    await assert.rejects(pending, /409/);

    const setTimer = global.setTimeout;
    global.setTimeout = (callback, ms) => setTimer(callback, ms === 3000 ? 5 : ms);
    try {
        global.fetch = (_, {signal}) => new Promise((resolve, reject) =>
            signal.addEventListener('abort', () => reject(new Error('aborted')), {once:true}));
        await assert.rejects(fresh.read(controller.signal), /camera_timeout/);
        global.fetch = async () => jpeg('9007199254740995');
        let finishDecode;
        global.createImageBitmap = () => new Promise(resolve => { finishDecode = resolve; });
        await assert.rejects(fresh.read(controller.signal), /camera_timeout/);
        finishDecode({width:8, height:8, close:() => closed++});
        await Promise.resolve();
        assert.equal(closed, 4);
    } finally { global.setTimeout = setTimer; }

    async function run(mode) {
        const aborter = new AbortController(), events = [];
        const points = ['FOUND','PENDING','NOT_FOUND','AMBIGUOUS'].map((status,index) => ({status,index}));
        let current = {device_count:4}, id = 0;
        const http = {
            status:async () => current,
            identify:async (action,index) => {
                events.push(index === undefined ? action : action + ':' + index);
                if (action === 'start' && mode === 'lost-start') throw new Error('transport');
                if (action === 'select' && mode === 'cancel-select') aborter.abort();
                current = {device_count:4, index, state:action, last_id:++id, remaining_ms:30000, output_valid:true};
                return current;
            }
        };
        const camera = {width:8, height:8, read:async () => {
            events.push('frame');
            if (current.state === 'select' && mode === 'cancel-frame') aborter.abort();
            if (current.state === 'select' && mode === 'expired') current.remaining_ms = 0;
            return {close() {}};
        }};
        const scan = scanCamera({
            http, camera, signal:aborter.signal, settings:{nx:8, delay:0, threshold:20},
            diagnosticIndex:mode === 'diagnostic' ? 0 : undefined,
            prepare:() => points, framePixels:() => current.state === 'blackout' ? pixels() : pixels([0,0,100]),
            update:() => events.push('result'), stopping:() => assert.fail('STOP')
        });
        if (mode === 'ok' || mode === 'diagnostic') await scan;
        else await assert.rejects(scan);
        assert.equal(events.at(-1), 'stop');
        if (mode === 'ok') {
            assert.deepEqual(events, ['frame','start','blackout','frame','select:1','frame','result',
                'select:2','frame','result','select:3','frame','result','stop']);
            assert(points.every(p => p.status === 'FOUND'));
        } else {
            assert.deepEqual(points.map(p => p.status), ['FOUND','PENDING','NOT_FOUND','AMBIGUOUS']);
            assert(!events.includes('select:2'));
            if (mode === 'diagnostic') assert.deepEqual(events, ['frame','start','blackout','frame','select:0','frame','result','stop']);
            if (mode === 'cancel-select') assert.deepEqual(events.slice(-2), ['select:1','stop']);
            if (mode === 'lost-start') assert.deepEqual(events, ['frame','start','stop']);
        }
    }
    for (const mode of ['ok','diagnostic','lost-start','cancel-select','cancel-frame','expired']) await run(mode);
    await checkZoomPreview();
    console.log('PASS camera contract, detection, partial map, retry, cancellation, STOP and zoom stream');
}

main().catch(error => { console.error(error); process.exitCode = 1; });
