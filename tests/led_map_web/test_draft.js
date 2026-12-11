'use strict';
/* Unit checks for the LED-MAP-003B draft state machine. Run from the repo root:
   node tests/led_map_web/test_draft.js */
const assert = require('node:assert/strict');
const {LedMap, MapDraft, mapLinks, lineCells} = require('../../web_interface/js/ledmap_model');

let done = 0;
function check(name, fn) {
    fn();
    done++;
    console.log('ok', name);
}

check('sequential numbering on an empty map', () => {
    const d = MapDraft.empty(8);
    assert.equal(d.cursor, 1);
    d.beginStroke();
    assert.deepEqual(d.touchCell(0,0,false), {assigned:0});
    assert.deepEqual(d.touchCell(1,0,false), {assigned:1});
    assert.deepEqual(d.touchCell(2,0,false), {assigned:2});
    assert.equal(d.cursor, 4);
    assert.equal(d.endStroke(), true);
    assert.equal(d.canUndo(), true);
});

check('revisiting a cell within a stroke spends no number', () => {
    const d = MapDraft.empty(4);
    d.beginStroke();
    d.touchCell(0,0,false);            /* number 1 */
    assert.equal(d.touchCell(0,0,false), null);              /* same-stroke re-entry: guarded */
    assert.deepEqual(d.touchCell(1,0,false), {assigned:1});
    assert.equal(d.cursor, 3);
    d.endStroke();
    d.beginStroke();
    assert.deepEqual(d.touchCell(0,0,false), {assigned:2});
    d.cancelStroke();
    assert.deepEqual(d.points[0],[0,0]);
    assert.deepEqual(d.points[1],[1,0]);
    assert.equal(d.points.filter(Boolean).length, 2);
});

check('a new stroke places a second LED at the same coordinate', () => {
    const d = MapDraft.empty(4);
    d.beginStroke();
    d.touchCell(0,0,false);
    d.touchCell(1,0,false);
    d.endStroke();
    d.beginStroke();
    assert.deepEqual(d.touchCell(0,0,false), {assigned:2});
    d.endStroke();
    assert.deepEqual(d.points[2],[0,0]);     /* coincident with number 1 */
    assert.deepEqual(d.indicesAt(0,0),[0,2]);
});

check('erase frees indices, keeps the cursor and other numbers', () => {
    const d = MapDraft.from(LedMap.generate(8,8,1,'rect','row'));
    const cursor = d.cursor;
    d.beginStroke();
    assert.deepEqual(d.touchCell(2,0,true),[2]);
    d.touchCell(4,0,true);
    d.endStroke();
    assert.equal(d.cursor, cursor);
    assert.deepEqual(d.points,[ [0,0],[1,0],null,[3,0],null,[5,0],[6,0],[7,0] ]);
});

check('removing one assignment preserves the other LEDs in its cell', () => {
    const d = MapDraft.from({width:2,height:1,points:[[0,0],[0,0],[1,0]]});
    d.removeAssignment(1);
    assert.deepEqual(d.indicesAt(0,0),[0]);
    assert.deepEqual(d.indicesAt(1,0),[2]);
    assert.equal(d.undo(),true);
    assert.deepEqual(d.indicesAt(0,0),[0,1]);
});

check('setCursor normalizes onto a free number', () => {
    const d = MapDraft.from(LedMap.generate(8,8,1,'rect','row'));
    d.beginStroke();
    d.touchCell(3,0,true);             /* number 4 freed */
    d.endStroke();
    d.setCursor(4);
    assert.equal(d.cursor, 4);               /* free: kept */
    d.setCursor(5);
    assert.equal(d.cursor, 9);               /* 5..8 are taken and 4 is behind: exhausted, no wraparound */
    d.setCursor(4);
    assert.equal(d.cursor, 4);
    d.setCursor(0);
    assert.equal(d.cursor, 4);               /* clamp to 1, but 1..3 are occupied: first free is 4 */
});

check('exhaustion stops numbering without wraparound', () => {
    const d = MapDraft.from(LedMap.generate(4,4,1,'rect','row'));
    assert.equal(d.exhausted, true);         /* fully assigned: cursor = max + 1 is out of range */
    assert.equal(d.cursor, 5);
    d.beginStroke();
    assert.deepEqual(d.touchCell(9,9,false), {exhausted:true});
    assert.deepEqual(d.touchCell(0,0,false), {exhausted:true});
    d.endStroke();
    assert.equal(d.endStroke(), false);      /* empty gesture created no history */
    assert.equal(d.points.filter(Boolean).length, 4);
});

check('mandatory scenario: restore 20..25 on a full 128 map in several strokes', () => {
    const d = MapDraft.from(LedMap.generate(128,16,8,'rect','row'));
    assert.equal(d.exhausted, true);
    /* erase numbers 20..25 (indices 19..24, row y=1, x=3..8) in one stroke */
    d.beginStroke();
    for (let i = 19; i <= 24; i++) d.touchCell(i % 16, 1, true, false);
    d.endStroke();
    for (let i = 19; i <= 24; i++) assert.equal(d.points[i], null, 'index ' + i);
    assert.equal(d.points.filter(Boolean).length, 122);
    assert.equal(d.exhausted, true);         /* erase did not change the exhausted cursor */
    /* the owner sets the next number to 20 */
    d.setCursor(20);
    assert.equal(d.cursor, 20);
    /* restore in three independent strokes: 20-21, 22-23, 24-25 */
    for (const [from,to] of [[19,20],[21,22],[23,24]]) {
        d.beginStroke();
        for (let i = from; i <= to; i++) assert.deepEqual(d.touchCell(i % 16, 1, false, false), {assigned:i});
        d.endStroke();
    }
    for (let i = 19; i <= 24; i++) assert.deepEqual(d.points[i],[i % 16,1], 'index ' + i);
    assert.equal(d.points.filter(Boolean).length, 128);
    assert.equal(d.exhausted, true);         /* numbering stops past 25: everything above is taken */
    assert.equal(d.cursor, 129);
});

check('undo/redo restore both the map and the cursor; one stroke is one entry', () => {
    const d = MapDraft.empty(8);
    d.beginStroke();
    d.touchCell(0,0,false);
    d.touchCell(1,0,false);
    d.endStroke();
    d.beginStroke();
    d.touchCell(2,0,false);
    d.endStroke();
    assert.equal(d.cursor, 4);
    d.undo();
    assert.deepEqual(d.points.map(p => p && [...p]), [[0,0],[1,0],null,null,null,null,null,null]);
    assert.equal(d.cursor, 3);               /* cursor travels with the snapshot */
    d.undo();
    assert.equal(d.points.filter(Boolean).length, 0);
    assert.equal(d.cursor, 1);
    assert.equal(d.canUndo(), false);
    d.redo();
    assert.equal(d.cursor, 3);
    d.redo();
    assert.equal(d.cursor, 4);
    assert.equal(d.canRedo(), false);
});

check('a cancelled stroke leaves no trace and no history', () => {
    const d = MapDraft.empty(4);
    d.beginStroke();
    d.touchCell(0,0,false);
    d.cancelStroke();
    assert.equal(d.points.filter(Boolean).length, 0);
    assert.equal(d.cursor, 1);
    assert.equal(d.canUndo(), false);
});

check('generate and import are reversible and set cursor to max + 1', () => {
    const d = MapDraft.empty(8);
    d.beginStroke();
    d.touchCell(3,3,false);            /* draft with number 1 at (3,3), cursor 2 */
    d.endStroke();
    d.applyGenerate(LedMap.generate(8,4,2,'rect','row_snake'));
    assert.equal(d.points.filter(Boolean).length, 8);
    assert.equal(d.cursor, 9);
    d.applyGenerate(LedMap.generate(8,8,1,'rect','row'));
    assert.deepEqual(d.points[0],[0,0]);
    assert.equal(d.cursor, 9);
    d.undo();                                /* back to the generated snake */
    assert.deepEqual(d.points[3],[3,0]);
    assert.equal(d.cursor, 9);
    d.undo();                                /* back to the drawn draft */
    assert.deepEqual(d.points[0],[3,3]);
    assert.equal(d.cursor, 2);
});

check('import replaces the draft and obeys the same cursor rule', () => {
    const d = MapDraft.empty(4);
    d.applyGenerate(LedMap.generate(4,4,1,'rect','row'));   /* full map, cursor 5 */
    d.applyGenerate({width:2, height:2, points:[[0,0],null,null,[1,1]]});
    assert.equal(d.cursor, 5);               /* assigned numbers are 1 and 4: max + 1 */
    d.undo();
    assert.equal(d.points.filter(Boolean).length, 4);
});

check('clear keeps the cursor; new resets the draft; both are reversible', () => {
    const d = MapDraft.from(LedMap.generate(4,4,1,'rect','row'));
    d.beginStroke(); d.touchCell(0,0,true); d.endStroke();
    const cursor = d.cursor;
    d.applyClear();
    assert.equal(d.points.filter(Boolean).length, 0);
    assert.equal(d.cursor, cursor);          /* clear does not move the cursor */
    d.applyNew();
    assert.equal(d.cursor, 1);
    assert.deepEqual([d.width,d.height],[4,1]);
    d.undo();
    assert.equal(d.points.filter(Boolean).length, 0);
    d.undo();
    assert.equal(d.points.filter(Boolean).length, 3);   /* one LED was erased before the clear */
    assert.equal(d.cursor, cursor);
});

check('resize is reversible and keeps points', () => {
    const d = MapDraft.from(LedMap.generate(4,4,1,'rect','row'));
    d.applyResize(2,2);
    assert.deepEqual([d.width,d.height],[2,2]);
    assert.deepEqual(d.points[3],[3,0]);
    d.undo();
    assert.deepEqual([d.width,d.height],[4,1]);
});

check('read replacement (replace) resets history and derives the cursor', () => {
    const d = MapDraft.empty(8);
    d.beginStroke(); d.touchCell(0,0,false); d.endStroke();
    assert.equal(d.canUndo(), true);
    d.replace(LedMap.generate(8,8,1,'rect','row'));
    assert.equal(d.canUndo(), false);
    assert.equal(d.canRedo(), false);
    assert.equal(d.cursor, 9);
});

check('mapLinks connects only consecutive assigned numbers', () => {
    const points = [[0,0],[1,0],null,[1,1],[2,1]];
    assert.deepEqual(mapLinks(points), [
        [[0,0],[1,0]],
        [[1,1],[2,1]],       /* the gap over number 3 breaks the line */
    ]);
    assert.deepEqual(mapLinks(Array(3).fill(null)), []);
});

check('lineCells visits every crossed cell once, endpoints included', () => {
    const seen = [];
    lineCells(0,0,2,1,(x,y) => seen.push([x,y]));
    assert.deepEqual(seen, [[0,0],[1,0],[2,1]]);    /* canonical Bresenham path */
    const vertical = [];
    lineCells(2,0,2,2,(x,y) => vertical.push([x,y]));
    assert.deepEqual(vertical, [[2,0],[2,1],[2,2]]); /* all crossed cells on a straight run */
    const single = [];
    lineCells(1,1,1,1,(x,y) => single.push([x,y]));
    assert.deepEqual(single, [[1,1]]);               /* zero-length hop is exactly one cell */
});

check('history is capped at 100 entries', () => {
    const d = MapDraft.empty(128);
    for (let i = 0; i < 150; i++) {
        d.beginStroke();
        d.touchCell(0, 0, i % 2 === 1, false);   /* alternate add/erase: every stroke is non-empty */
        d.endStroke();
    }
    assert.equal(d.undoStack.length, 100);
    assert.equal(d.canRedo(), false);
});

check('crop removes only outer padding and keeps indices, overlaps and cursor through Undo/Redo', () => {
    const map = {width:12, height:10, points:[null,[2,3],null,[7,6],[2,3],null]};
    const draft = MapDraft.from(map);
    draft.setCursor(3);
    assert.equal(draft.applyCrop(), true);
    const cropped = {width:6, height:4, points:[null,[0,0],null,[5,3],[0,0],null]};
    assert.deepEqual(draft.map(), cropped);
    assert.equal(draft.cursor, 3);
    assert.equal(draft.applyCrop(), false);
    assert.equal(draft.undo(), true);
    assert.deepEqual(draft.map(), map);
    assert.equal(draft.canUndo(), false);
    assert.equal(draft.redo(), true);
    assert.deepEqual(draft.map(), cropped);
    assert.equal(draft.cursor, 3);
});

check('crop handles empty, already tight and single-LED maps', () => {
    const empty = MapDraft.empty(4);
    assert.equal(empty.applyCrop(), false);
    assert.equal(empty.canUndo(), false);
    const tight = {width:4, height:4, points:[[0,3],null,[3,0]]};
    assert.equal(LedMap.crop(tight), tight);
    const single = {width:8, height:12, points:[null,null,[7,5]]};
    assert.deepEqual(LedMap.crop(single), {width:1, height:1, points:[null,null,[0,0]]});
    assert.deepEqual(single.points, [null,null,[7,5]]);
});

console.log('PASS', done, 'MapDraft checks');
