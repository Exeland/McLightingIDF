const assert = require('node:assert/strict');
const {LedMap, MapDraft} = require('../../web_interface/js/ledmap_model');
const {MapHttp, MapIdentify} = require('../../web_interface/js/ledmap_http');

const golden = Uint8Array.from([1,0,3,0,0,1,2,0,255,1,0,0,0,0,5]);
assert.deepEqual(LedMap.encode(LedMap.decode(golden)),golden);
for (const count of [1,8,17,127,128]) {
    const source = LedMap.empty(count,256,256);
    source.points[0] = [255,255];
    if (count > 1) source.points[count - 1] = [255,255];
    const encoded = LedMap.encode(source);
    assert.deepEqual(LedMap.decode(encoded),source);
    if (count % 8) {
        encoded[encoded.length - 1] |= 128;
        assert.throws(() => LedMap.decode(encoded));
    }
    const cell = LedMap.empty(count,1,1);
    assert.deepEqual(LedMap.decode(LedMap.encode(cell)),cell);
}
for (const count of [129,384]) {
    const encoded = new Uint8Array(LedMap.size(count)); encoded.set([1,0,count & 255,count >> 8,1,0,1,0]);
    assert.throws(() => LedMap.decode(encoded));
}
assert.throws(() => LedMap.decode(golden.slice(0,-1)));
const bad = Uint8Array.from(golden); bad[9] = 2;
assert.throws(() => LedMap.decode(bad));
assert.deepEqual(LedMap.generate(5,3,2,'rect','row_snake').points,[[0,0],[1,0],[2,0],[2,1],[1,1]]);
assert.deepEqual(LedMap.generate(5,3,2,'rect','column_snake').points,[[0,0],[0,1],[1,1],[1,0],[2,0]]);
for (const [shape,orders] of [['rect',['row','column']],['line',['left','right','up','down']],['circle',['cw','ccw']]]) {
    for (const order of orders) assert.equal(LedMap.encode(LedMap.generate(8,8,8,shape,order)).length,25);
}
assert.throws(() => LedMap.generate(17,4,4,'rect','row'));
assert.equal(LedMap.generate(128,2,2,'circle','cw').points.length,128);

// Version 1 was originally exported by the "Copy JSON" action.
const legacyJson = '{"version":1,"count":4,"width":256,"height":3,"points":[[255,2],null,[255,2],null]}';
const imported = LedMap.fromJson(legacyJson);
assert.deepEqual(LedMap.toJson(imported), JSON.parse(legacyJson));
assert.deepEqual(LedMap.fromJson(JSON.stringify(LedMap.toJson(imported), null, 2)), imported);
assert.deepEqual(LedMap.toJson(LedMap.decode(LedMap.encode(imported))), JSON.parse(legacyJson));
for (const [invalid, key] of [
    ['{"version":', 'map_file_json'],
    [legacyJson.replace('"version":1', '"version":2'), 'map_file_schema'],
    [legacyJson.replace('"width":256', '"width":4,"width":256'), 'map_file_schema'],
    [legacyJson.replace('"width":256', '"\\u0077idth":4,"width":256'), 'map_file_schema'],
    [legacyJson.replace('"width":256', '"width":257'), 'map_file_dimensions'],
    [legacyJson.replace('"count":4', '"count":3'), 'map_file_count'],
    [legacyJson.replace('[255,2]', '[256,2]'), 'map_file_point'],
    [legacyJson.replace('[255,2]', '[255,2,0]'), 'map_file_point'],
    [legacyJson.replace('[255,2]', '{"index":0,"x":255,"y":2}'), 'map_file_schema'],
    [legacyJson.replace('null', 'false'), 'map_file_point']
]) assert.throws(() => LedMap.fromJson(invalid), {message:key});
const draft = MapDraft.empty(4);
const original = draft.snapshot();
draft.applyGenerate(imported);
assert.deepEqual(draft.map(), imported);
assert(draft.undo());
assert.deepEqual(draft.snapshot(), original);
assert(!draft.canUndo());
assert(draft.redo());
assert.deepEqual(draft.map(), imported);
console.log('PASS JSON v1 compatibility, BIN round trip, validation and import Undo/Redo');

module.exports = (async () => {
    const history = [];
    const http = new MapHttp();
    http.json = async () => { throw Object.assign(new Error(),{status:504,response:'{"command_id":7}'}); };
    http.status = async () => ({pending:false,last_id:7,last_result:'ok',state:'selected',index:2,output_valid:true});
    assert.equal((await http.identify('select',2)).index,2);
    await assert.rejects(http.identify('select',3));
    http.json = async uri => {
        assert.equal(uri, 'ledidentify/select?index=2&brightness=64&color=00ff00');
        return {result:'ok', command_id:8};
    };
    const selected = {pending:false,last_id:8,last_result:'ok',state:'selected',index:2,output_valid:true};
    http.status = async () => ({...selected,brightness:4,color:'000400'});
    assert.equal((await http.identify('select',2,{brightness:64,color:0x00ff00})).brightness,4);
    http.status = async () => ({...selected,brightness:4,color:'040404'});
    await assert.rejects(http.identify('select',2,{brightness:64,color:0x00ff00}), /map_identify_error/);
    http.json = async uri => {
        assert.equal(uri, 'ledidentify/select?index=2&brightness=64&color=ff00ff');
        return {result:'ok', command_id:8};
    };
    http.status = async () => ({...selected,brightness:4,color:'040004'});
    assert.equal((await http.identify('select',2,{brightness:64,color:0xff00ff})).color,'040004');
    let unblock;
    const fake = {identify:async (action,index) => {
        history.push([action,index]);
        if (action === 'start') await new Promise(resolve => { unblock = resolve; });
        return {state:action,index};
    }};
    const identify = new MapIdentify(fake,() => {},error => { throw error; });
    const start = identify.start(0);
    identify.select(1); identify.select(2); identify.select(3);
    unblock(); await start;
    await identify.stop();
    assert.deepEqual(history,[['start',0],['select',3],['stop',undefined]]);
    let displayed;
    fake.status = async () => ({state:'normal',output_valid:true});
    const expired = new MapIdentify(fake,state => { displayed = state; },error => { throw error; });
    const restart = expired.start(2);
    unblock(); await restart;
    const commandCount = history.length;
    await expired.queue('refresh');
    assert.equal(displayed.state,'normal');
    assert.equal(expired.enabled,false);
    assert.equal(history.length,commandCount);
    console.log('PASS Binary v1, geometry, SELECT coalescing, late confirmation, STOP and device timeout');
})();
