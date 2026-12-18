'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {CameraRegistration} = require('../../web_interface/js/ledmap_registration');
const {CameraGrid, scanCamera, cameraScanConfig, cameraScanRgb1, colorDirection, chooseScanColor, probeIndexes} = require('../../web_interface/js/ledmap_scan');

const found = {status:'FOUND',grid:[3,4]};
const miss = {status:'NOT_FOUND'};
const colors = [cameraScanConfig,cameraScanRgb1];
const choose = (a,b) => chooseScanColor(colors,new Map([[0,a],[1,b]]));
assert.equal(choose([found,found],[found,found]).main,cameraScanConfig);
assert.equal(choose([miss,found],[found,found]).main,cameraScanRgb1);
assert.equal(choose([{status:'AMBIGUOUS',reason:'REGISTRATION_FAILED'},found],[found,found]).main,cameraScanConfig);
assert(choose([found,{...found,grid:[5,4]}],[found,found]).conflict.has(0));
assert.deepEqual(probeIndexes(1),[0]);
assert.deepEqual(probeIndexes(128),[32,95]);

const zero = {dx:0, dy:0};
const w = 161, h = 129;
const texture = (x, y) => 80 + 27 * Math.sin(x / 8 + y / 16) +
    21 * Math.cos(y / 6 - x / 24) + 10 * Math.sin(x / 3 - y / 8);

function frame(dx = 0, dy = 0, led, scene = texture) {
    const brightness = new Float32Array(w * h);
    for (let y = 0; y < h; y++)
        for (let x = 0; x < w; x++)
            brightness[y * w + x] = scene(x - dx, y - dy) +
                (led && Math.abs(x - dx - led[0]) <= 2 && Math.abs(y - dy - led[1]) <= 2 ? 110 : 0);
    return brightness;
}

function rgba(brightness) {
    const pixels = new Uint8ClampedArray(brightness.length * 4);
    for (let i = 0; i < brightness.length; i++) pixels.fill(brightness[i], 4 * i, 4 * i + 3);
    return pixels;
}

async function pass({frames, points, compensate = true, originalRegistration, aborter = new AbortController(), selecting,
    automaticRetries, algorithm, stage, calls = [], config, record, candidates}) {
    let command, frameIndex = -1;
    const updates = [], shifts = [];
    const http = {
        status:async () => command || {device_count:points.length},
        identify:async (action, index) => {
            calls.push([action,index]);
            command = {device_count:points.length, state:action, index, remaining_ms:30000,
                output_valid:true, last_id:calls.length};
            return command;
        }
    };
    const camera = {width:w, height:h, read:async () => {
        const data = frames[frameIndex++];
        if (data instanceof Error) throw data;
        return {data, close() {}};
    }};
    let registration;
    await scanCamera({
        http, camera, signal:aborter.signal, settings:{nx:40, delay:0, threshold:20, compensate, algorithm,...config},
        prepare:() => points, framePixels:bitmap => bitmap.data instanceof Uint8ClampedArray ? bitmap.data : rgba(bitmap.data), originalRegistration,
        saveRegistration:value => { registration = value; }, displayFrame:shift => shifts.push([shift.dx,shift.dy]),
        update:point => updates.push(point), selecting, automaticRetries, stage, record, candidates, stopping:() => assert.fail('STOP')
    });
    return {registration, calls, updates, shifts, count:frameIndex};
}

async function synthetic() {
    const reference = frame(), alignment = new CameraRegistration(reference, w, h);
    const grid = new CameraGrid(w, h, 40);
    for (const [dx,dy] of [[0,0],[4,-5],[-5,3]]) {
        const current = frame(dx,dy);
        const registered = await alignment.align(current);
        assert(registered.ok, JSON.stringify(registered));
        assert.deepEqual([registered.dx, registered.dy], [dx,dy]);
        await grid.alignedDifference(reference, current, zero, registered, grid.delta, undefined, 1);
        assert.equal(grid.detectDelta(1).status, 'NOT_FOUND');
        assert.equal(Math.max(...grid.delta), 0);
    }
    const flat = frame(0,0,null,() => 100);
    assert.equal((await new CameraRegistration(flat,w,h).align(flat)).reason, 'texture');
    assert.equal((await alignment.align(frame(alignment.range + 3, 0))).ok, false);
    const stripes = frame(0,0,null,(x,y) => 100 + 50 * Math.sin(x / 3) + y / 5);
    assert.equal((await new CameraRegistration(stripes,w,h).align(stripes)).ok, false);

    const points = [{status:'PENDING'}, {status:'FOUND', image:[10,10]}];
    const first = await pass({frames:[reference,frame(3,-4,[82,46])],points});
    assert.deepEqual(first.shifts, [[0,0],[3,-4]]);
    assert.equal(points[0].status, 'FOUND');
    assert(Math.hypot(points[0].image[0] - 82, points[0].image[1] - 46) < 3);
    const previous = points[0];
    points[1] = {status:'PENDING'};
    const retry = await pass({frames:[frame(-3,4),frame(5,2,[63,78])],points,
        originalRegistration:first.registration});
    assert.deepEqual(retry.shifts, [[-3,4],[5,2]]);
    assert.equal(points[0], previous);
    assert(Math.hypot(points[1].image[0] - 63, points[1].image[1] - 78) < 3);

    const missing = [{status:'PENDING'}];
    const failed = await pass({frames:[reference,flat,flat],points:missing});
    assert.equal(failed.count, 3);
    assert.deepEqual(failed.calls.map(([action]) => action), ['start','blackout','select','stop']);
    assert.equal(missing[0].status, 'AMBIGUOUS');
    assert.equal(missing[0].reason, 'REGISTRATION_FAILED');
    assert.equal(missing[0].image, undefined);
    const raw = await pass({frames:[reference,frame(0,0,[82,46])],points:[{status:'PENDING'}],compensate:false});
    assert.equal(raw.updates[0].status, 'FOUND');
    assert.equal(raw.updates[0].registration, undefined);
    const aborter = new AbortController();
    const cancelled = [{status:'PENDING'}];
    await assert.rejects(pass({frames:[reference,frame(3,-4,[82,46])],points:cancelled,aborter,
        selecting:() => aborter.abort()}), /camera_scan_cancelled/);
    assert.equal(cancelled[0].status, 'PENDING');
    const duringSearch = new AbortController();
    const large = new Float32Array(960 * 1280);
    for (let i = 0; i < large.length; i++) large[i] = texture(i % 960, Math.floor(i / 960));
    const largeAlignment = new CameraRegistration(large,960,1280);
    await largeAlignment.prepare();
    const pending = largeAlignment.align(large, duringSearch.signal);
    setTimeout(() => duringSearch.abort(), 0);
    await assert.rejects(pending, /camera_scan_cancelled/);
    console.log('PASS translation, odd dimensions, confidence, edges, retry basis, disable and cancellation');
}

async function automatic() {
    const reference = frame(), spot = [82,46], other = [62,78];
    const one = await pass({
        frames:[reference,frame(2,-1,spot)],points:[{status:'PENDING'}],automaticRetries:true
    });
    assert.deepEqual(one.calls.map(([action]) => action), ['start','blackout','select','stop']);
    const twoPeaks = frame(0,0,spot);
    for (let y = other[1] - 2; y <= other[1] + 2; y++)
        for (let x = other[0] - 2; x <= other[0] + 2; x++) twoPeaks[y*w+x] += 110;
    const phases = [];
    const points = Array.from({length:4}, () => ({status:'PENDING'}));
    const measured = await pass({points, automaticRetries:true, algorithm:'ambiguity',
        frames:[reference,frame(2,-1,spot),reference,twoPeaks,reference,
            frame(-3,4),frame(5,2,other),frame(2,2),frame(-2,-3),
            frame(3,2),frame(4,4),
            frame(-3,4),frame(5,2,other)],
        stage:(...event) => phases.push(event)
    });
    assert.deepEqual(phases,[['main',4],['retry1',3],['retry2',2]]);
    assert.deepEqual(measured.calls,[['start',undefined],['blackout',undefined],['select',0],['select',1],
        ['select',2],['select',3],['blackout',undefined],['select',1],['select',2],['select',3],
        ['blackout',undefined],['select',2],['blackout',undefined],['select',3],['stop',undefined]]);
    assert.equal(measured.updates[2].status,'AMBIGUOUS');
    assert.equal(points[0],measured.updates[0]);
    assert.equal(points[1],measured.updates[4]);
    assert.deepEqual(points.map(p => p.status),['FOUND','FOUND','NOT_FOUND','FOUND']);
    assert(Math.hypot(points[3].image[0] - other[0], points[3].image[1] - other[1]) < 3);
    assert.deepEqual(measured.shifts.at(-1),[5,2]);
    for (const phase of ['main','retry1','retry2']) {
        const aborter = new AbortController(), trace = [];
        const remaining = [{status:'PENDING'}, {status:'FOUND',image:[1,2]}];
        const found = remaining[1];
        await assert.rejects(pass({frames:Array(8).fill(reference),points:remaining,automaticRetries:true,
            aborter,calls:trace,stage:name => { if (name === phase) aborter.abort(); }}), /camera_scan_cancelled/);
        assert.deepEqual(trace.at(-1),['stop',undefined]);
        assert.equal(trace.filter(([action]) => action === 'stop').length,1);
        assert.equal(trace.filter(([action]) => action === 'select').length,['main','retry1','retry2'].indexOf(phase));
        assert.equal(remaining[1],found);
    }
    const trace = [], pending = [{status:'PENDING'},{status:'PENDING'}];
    await assert.rejects(pass({frames:[reference,frame(0,0,spot),reference,frame(0,0,null,() => 100)],
        points:pending,automaticRetries:true,calls:trace}), /camera_scan_full_required/);
    assert.equal(pending[0].status,'FOUND');
    assert.equal(pending[1].status,'NOT_FOUND');
    assert.deepEqual(trace.at(-1),['stop',undefined]);
    const transportTrace = [], interrupted = [{status:'PENDING'}];
    await assert.rejects(pass({frames:[reference,reference,reference,new Error('camera_fresh_503')],
        points:interrupted,automaticRetries:true,calls:transportTrace}), /camera_fresh_503/);
    assert.deepEqual(transportTrace.map(([action]) => action), ['start','blackout','select','blackout','select','stop']);
    assert.equal(interrupted[0].status,'NOT_FOUND');
    console.log('PASS automatic retry stages, OFF/ON coordinates, exclusions, bounded attempts and STOP');
}

async function color() {
    const imageW = 29, imageH = 23, dx = 2, dy = -1;
    const grid = new CameraGrid(imageW, imageH, 13);
    const background = new Uint8ClampedArray(imageW * imageH * 4).fill(100);
    const current = new Uint8ClampedArray(background.length).fill(130);
    const direction = colorDirection(cameraScanRgb1.signature);
    assert.equal(colorDirection([1,1,1]), null);
    await grid.alignedDifference(background,current,zero,{dx,dy},grid.delta,undefined,3,direction);
    assert(Math.max(...grid.delta) < 1e-10);
    const fillPatch = (x,y) => {
        for (let row = grid.yEdge(y); row < grid.yEdge(y+1); row++)
            for (let col = grid.xEdge(x); col < grid.xEdge(x+1); col++)
                current.set([80,150,80,255],((row+dy)*imageW+col+dx)*4);
    };
    fillPatch(6,5);
    await grid.alignedDifference(background,current,zero,{dx,dy},grid.delta,undefined,3,direction);
    const expected = -20*direction[0] + 50*direction[1] - 20*direction[2];
    assert(Math.abs(grid.delta[5*grid.width+6] - expected) < 1e-9);
    assert.equal(grid.delta[grid.width-1],0);
    assert.deepEqual(grid.detectDelta(12,'ambiguity').grid,[6,5]);
    fillPatch(8,7);
    await grid.alignedDifference(background,current,zero,{dx,dy},grid.delta,undefined,3,direction);
    assert.equal(grid.detectDelta(12,'ambiguity').status,'AMBIGUOUS');
    assert.equal(grid.detectDelta(12,'global').status,'FOUND');
    console.log('PASS RGB projection, achromatic suppression, signed differences, alignment and ambiguity');
}

async function rgb2() {
    assert.equal(cameraScanConfig.version,'RGB-2');
    assert.equal(cameraScanConfig.illumination.color,0xff00ff);
    const direction = colorDirection(cameraScanConfig.signature);
    assert(direction[0] > 0 && direction[1] < 0 && direction[0] === direction[2]);
    const phases = [], records = [], trace = [];
    const points = [{status:'PENDING'},{status:'FOUND',image:[1,2]}];
    const received = points[1];
    const background = frame();
    await pass({frames:[background,background,background],points,automaticRetries:true,calls:trace,
        config:{...cameraScanConfig,delay:0}, stage:(...event) => phases.push(event),record:entry => records.push(entry)});
    assert.deepEqual(phases,[['main',1],['retry',1]]);
    assert.deepEqual(trace.map(([action]) => action),['start','blackout','select','select','stop']);
    assert.equal(points[1],received);
    assert.deepEqual(records.map(r => [r.pass,r.index,r.off.commandId,r.requested.color]),
        [[1,0,2,0xff00ff],[2,0,2,0xff00ff]]);
    assert(records.every(r => r.ncc[0].ok && r.result.status==='NOT_FOUND'));
    const aborter = new AbortController(), cancelled = [];
    await assert.rejects(pass({frames:[background,background],points:[{status:'PENDING'}],automaticRetries:true,
        config:{...cameraScanConfig,delay:0}, aborter, calls:cancelled,
        stage:name => { if (name === 'retry') aborter.abort(); }}), /camera_scan_cancelled/);
    assert.deepEqual(cancelled.map(([action]) => action),['start','blackout','select','stop']);
    console.log('PASS RGB-2 color, single retry, shared OFF and diagnostic record');
}

async function adaptive() {
    const background = frame();
    const shade = channels => {
        const pixels = rgba(background);
        for (let y=43;y<51;y++) for (let x=78;x<86;x++)
            for (const c of channels) pixels[(y*w+x)*4+c] += 110;
        return pixels;
    };
    const points = [{status:'PENDING'}], records = [];
    const scanned = await pass({frames:[background,shade([0,2]),shade([1])],points,
        config:{...cameraScanConfig,delay:0}, candidates:colors, automaticRetries:true,
        record:entry => records.push(entry)});
    assert.equal(points[0].status,'FOUND');
    assert.deepEqual(scanned.calls.map(([action]) => action),['start','blackout','select','select','stop']);
    assert.equal(records.find(x => x.type==='decision').color,0xff00ff);
    const controller = new AbortController(), trace = [];
    await assert.rejects(pass({frames:[background],points:[{status:'PENDING'}],
        config:{...cameraScanConfig,delay:0}, candidates:colors,calls:trace,
        aborter:controller,stage:name => { if (name==='probe') controller.abort(); }}), /camera_scan_cancelled/);
    assert.deepEqual(trace.map(([action])=>action),['start','blackout','stop']);
    console.log('PASS adaptive tie, probe reuse, small map and probe cancellation');
}

async function fixtures(directory) {
    for (const [index, [x,y]] of [[.554,.219],[.489,.217],[.47,.243],[.577,.307]].entries()) {
        function read(kind) {
            const data = fs.readFileSync(path.join(directory, (index + 1) + '_' + kind + '.f32'));
            const brightness = new Uint16Array(480 * 640);
            assert.equal(data.length, brightness.length * 4);
            for (let i = 0; i < brightness.length; i++) brightness[i] = Math.round(data.readFloatLE(i * 4) * 3);
            return brightness;
        }
        const reference = read('off'), current = read('on');
        const registration = new CameraRegistration(reference,480,640,3);
        const grid = new CameraGrid(480,640,60);
        await registration.prepare();
        const started = performance.now();
        const shift = await registration.align(current);
        assert(shift.ok, JSON.stringify(shift));
        await grid.alignedDifference(reference,current,zero,shift,grid.delta);
        const found = grid.detectDelta(20);
        assert.equal(found.status, 'FOUND');
        const error = Math.hypot((found.image[0] + shift.dx + 0.5) / 8 - x * 60,
            (found.image[1] + shift.dy + 0.5) / 8 - y * 80);
        console.log('pair', index + 1, 'offset', shift.dx, shift.dy, 'NCC', shift.ncc.toFixed(3),
            'error', error.toFixed(3), 'registration', shift.ms.toFixed(1), 'total', (performance.now() - started).toFixed(1), 'ms');
        assert(error <= 1);
    }
}

(async () => {
    await synthetic();
    await automatic();
    await color();
    await rgb2();
    await adaptive();
    if (process.argv[2]) await fixtures(process.argv[2]);
})().catch(error => { console.error(error); process.exitCode = 1; });
