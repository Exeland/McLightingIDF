'use strict';

const LedMap = (() => {
    const max = 128;
    const integer = (n, low, high) => Number.isInteger(n) && n >= low && n <= high;
    const dimensions = (width, height) => integer(width, 1, 256) && integer(height, 1, 256);
    const size = count => 8 + 2 * count + Math.ceil(count / 8);
    const empty = (count, width = Math.min(count, 16), height = Math.ceil(count / width)) =>
        ({width, height, points:Array(count).fill(null)});
    const validPoint = (point, width, height) => Array.isArray(point) && point.length === 2 &&
        integer(point[0], 0, width - 1) && integer(point[1], 0, height - 1);
    function encode({width, height, points}) {
        const count = points.length;
        if (!integer(count, 1, max) || !dimensions(width, height)) throw new Error('map_invalid');
        const data = new Uint8Array(size(count)), header = new DataView(data.buffer);
        [1, count, width, height].forEach((value, i) => header.setUint16(i * 2, value, true));
        points.forEach((point, i) => {
            if (!point) return;
            if (!validPoint(point, width, height)) throw new Error('map_invalid');
            data.set(point, 8 + 2 * i); data[8 + 2 * count + (i >> 3)] |= 1 << (i & 7);
        });
        return data;
    }
    function decode(data) {
        if (data.length < 11 || data.length > size(max)) throw new Error('map_invalid_length');
        const header = new DataView(data.buffer, data.byteOffset, data.byteLength);
        const [version, count, width, height] = [0,2,4,6].map(i => header.getUint16(i, true));
        if (version !== 1 || !dimensions(width,height)) throw new Error('map_invalid');
        if (!integer(count,1,max)) throw new Error('map_bad_count');
        if (data.length !== size(count) || ((count & 7) && (data[data.length - 1] >> (count & 7)))) throw new Error('map_invalid');
        const map = empty(count,width,height);
        for (let i = 0; i < count; i++) {
            if (!(data[8 + 2 * count + (i >> 3)] & (1 << (i & 7)))) continue;
            const x = data[8 + 2 * i], y = data[9 + 2 * i];
            if (x >= width || y >= height) throw new Error('map_invalid');
            map.points[i] = [x,y];
        }
        return map;
    }
    function toJson({width, height, points}) {
        return {version:1, count:points.length, width, height, points};
    }

    function fromJson(text) {
        let value;
        try { value = JSON.parse(text); }
        catch (_) { throw new Error('map_file_json'); }
        if (!value || value.version !== 1 || !Array.isArray(value.points))
            throw new Error('map_file_schema');
        // JSON.parse keeps the last value of repeated keys. The supported format
        // has keys only at the root and places physical indices in the array.
        const fields = new Set(['version','count','width','height','points']);
        for (const [, key] of text.matchAll(/("(?:\\[\s\S]|[^"\\])*")\s*:/g))
            if (!fields.delete(JSON.parse(key))) throw new Error('map_file_schema');
        if (fields.size) throw new Error('map_file_schema');
        const {width, height, count, points} = value;
        if (!dimensions(width, height)) throw new Error('map_file_dimensions');
        if (!integer(count, 1, max) || points.length !== count) throw new Error('map_file_count');
        const badIndex = points.findIndex(point => point !== null && !validPoint(point, width, height));
        if (badIndex >= 0) throw Object.assign(new Error('map_file_point'), {index:badIndex});
        return {width, height, points};
    }
    function generate(count, width, height, shape, order) {
        if (!integer(count,1,max) || !dimensions(width,height)) throw new Error('map_invalid');
        const map = empty(count,width,height);
        if ((shape === 'rect' && width * height < count) ||
            (shape === 'line' && (order === 'down' || order === 'up' ? height : width) < count))
            throw new Error('map_geometry_small');
        if (shape === 'circle' && Math.min(width,height) < 2 && count > 1) throw new Error('map_geometry_small');
        map.points = map.points.map((_, i) => {
            if (shape === 'line') {
                if (order === 'up' || order === 'down') return [Math.floor((width - 1) / 2), order === 'up' ? height - 1 - i : i];
                return [order === 'left' ? width - 1 - i : i, Math.floor((height - 1) / 2)];
            }
            if (shape === 'circle') {
                const angle = -Math.PI / 2 + (order === 'ccw' ? -1 : 1) * 2 * Math.PI * i / count;
                const radius = (Math.min(width,height) - 1) / 2;
                return [Math.round((width - 1) / 2 + radius * Math.cos(angle)), Math.round((height - 1) / 2 + radius * Math.sin(angle))];
            }
            const columns = order.startsWith('column'), span = columns ? height : width;
            const major = Math.floor(i / span), minor = i % span;
            const axis = order.endsWith('snake') && major % 2 ? span - 1 - minor : minor;
            return columns ? [major,axis] : [axis,major];
        });
        return map;
    }
    function crop(map) {
        let minX = map.width, minY = map.height, maxX = -1, maxY = -1;
        for (const point of map.points) {
            if (!point) continue;
            const [x,y] = point;
            minX = Math.min(minX, x);
            minY = Math.min(minY, y);
            maxX = Math.max(maxX, x);
            maxY = Math.max(maxY, y);
        }
        if (maxX < 0 || (minX === 0 && minY === 0 && maxX === map.width - 1 && maxY === map.height - 1))
            return map;
        return {width:maxX - minX + 1, height:maxY - minY + 1,
            points:map.points.map(point => point && [point[0] - minX, point[1] - minY])};
    }

    const same = (a,b) => !!a && !!b && a.length === b.length && a.every((value,i) => value === b[i]);
    return {max, integer, dimensions, size, empty, encode, decode, toJson, fromJson, generate, crop, same};
})();

/* Working draft: points, numbering cursor and undo/redo history. DOM-free so
   unit tests drive every rule directly. One continuous stroke is exactly one
   history entry; the cursor travels with the map in every snapshot. */
class MapDraft {
    constructor(width, height, points, cursor) {
        this.width = width;
        this.height = height;
        this.points = points;               /* [x,y] | null, index = physical number - 1 */
        this.cursor = cursor;               /* next number; points[cursor-1] is always free; > count = exhausted */
        this.undoStack = [];
        this.redoStack = [];
        this.strokeBefore = undefined;
        this.strokeOps = undefined;
        this.strokeVisited = undefined;
    }
    static from(map) {
        const draft = new MapDraft(map.width, map.height, map.points.map(p => p && [...p]), 0);
        draft.cursor = draft.derivedCursor();   /* load/import rule: max assigned + 1, empty map = 1 */
        return draft;
    }
    static empty(count) { return MapDraft.from(LedMap.empty(count)); }
    get count() { return this.points.length; }
    get exhausted() { return this.cursor > this.count; }
    map() { return {width:this.width, height:this.height, points:this.points}; }
    snapshot() {
        return {width:this.width, height:this.height,
                points:this.points.map(p => p && [...p]), cursor:this.cursor};
    }
    restore(state) {
        this.width = state.width; this.height = state.height;
        this.points = state.points.map(p => p && [...p]);
        this.cursor = state.cursor;
    }
    maxIndex() {
        for (let i = this.count - 1; i >= 0; i--) if (this.points[i]) return i;
        return -1;
    }
    derivedCursor() { const m = this.maxIndex(); return m < 0 ? 1 : m + 2; }
    nextAfter(index) {
        for (let i = index + 1; i < this.count; i++) if (!this.points[i]) return i + 1;
        return this.count + 1;
    }
    normalize(value) {                      /* first free number >= value; never an occupied one */
        let i = Math.max(1, Math.min(this.count + 1, Math.round(value))) - 1;
        while (i < this.count && this.points[i]) i++;
        return i < this.count ? i + 1 : this.count + 1;
    }
    setCursor(value) { this.cursor = this.normalize(value); }
    indicesAt(x, y) { return this.points.flatMap((p, i) => p && p[0] === x && p[1] === y ? [i] : []); }
    removeAssignment(index) {
        if (!this.points[index]) return;
        this._beginChange();
        this.points[index] = null;
    }
    _beginChange() {
        this.undoStack.push(this.snapshot());
        this.redoStack.length = 0;
        if (this.undoStack.length > 100) this.undoStack.shift();
    }
    canUndo() { return this.undoStack.length > 0; }
    canRedo() { return this.redoStack.length > 0; }
    undo() {
        if (!this.undoStack.length) return false;
        this.redoStack.push(this.snapshot());
        this.restore(this.undoStack.pop());
        return true;
    }
    redo() {
        if (!this.redoStack.length) return false;
        this.undoStack.push(this.snapshot());
        this.restore(this.redoStack.pop());
        return true;
    }
    beginStroke() {
        this.strokeBefore = this.snapshot();
        this.strokeOps = [];
        this.strokeVisited = new Set();
    }
    touchCell(x, y, erase) {
        if (!this.strokeOps) return null;
        const key = x + ',' + y;
        if (this.strokeVisited.has(key)) return null;   /* revisiting a cell spends no number */
        this.strokeVisited.add(key);
        if (erase) {
            const ids = this.indicesAt(x, y);
            for (const i of ids) { this.strokeOps.push([i, this.points[i]]); this.points[i] = null; }
            return ids;
        }
        if (this.exhausted) return {exhausted:true};
        let i = this.cursor - 1;
        while (i < this.count && this.points[i]) i++;
        if (i >= this.count) { this.cursor = this.count + 1; return {exhausted:true}; }
        this.strokeOps.push([i, this.points[i]]);
        this.points[i] = [x,y];
        this.cursor = this.nextAfter(i);        /* strictly sequential past the assigned number */
        return {assigned:i};
    }
    endStroke() {
        const before = this.strokeBefore, ops = this.strokeOps;
        this.strokeBefore = this.strokeOps = this.strokeVisited = undefined;
        if (!ops || !ops.length) return false;  /* an empty gesture creates no history entry */
        this.undoStack.push(before);
        this.redoStack.length = 0;
        if (this.undoStack.length > 100) this.undoStack.shift();
        return true;
    }
    cancelStroke() {                        /* e.g. a second finger lands: revert the partial stroke */
        if (this.strokeBefore) this.restore(this.strokeBefore);
        this.strokeBefore = this.strokeOps = this.strokeVisited = undefined;
    }
    replace(map) {                          /* document replacement from the device: history reset */
        this.width = map.width; this.height = map.height;
        this.points = map.points.map(p => p && [...p]);
        this.cursor = this.derivedCursor();
        this.undoStack.length = 0;
        this.redoStack.length = 0;
    }
    applyGenerate(map) {
        this._beginChange();
        this.width = map.width; this.height = map.height;
        this.points = map.points.map(p => p && [...p]);
        this.cursor = this.derivedCursor();
    }
    applyCrop() {
        const map = this.map(), cropped = LedMap.crop(map);
        if (cropped === map) return false;
        this._beginChange();
        this.width = cropped.width;
        this.height = cropped.height;
        this.points = cropped.points;
        return true;
    }
    applyClear() { this._beginChange(); this.points.fill(null); }
    applyNew() {
        this._beginChange();
        this.width = Math.min(this.count, 16);
        this.height = Math.ceil(this.count / this.width);
        this.points.fill(null);
        this.cursor = 1;
    }
    applyResize(width, height) { this._beginChange(); this.width = width; this.height = height; }
}

/* Connection segments: only between consecutive assigned physical numbers;
   a gap in numbering breaks the line. */
function mapLinks(points) {
    const out = [];
    for (let i = 0; i + 1 < points.length; i++)
        if (points[i] && points[i + 1]) out.push([points[i], points[i + 1]]);
    return out;
}

/* Bresenham over cells, both endpoints included; a zero-length hop is one cell. */
function lineCells(x0, y0, x1, y1, visit) {
    const dx = Math.abs(x1 - x0), dy = Math.abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    let err = dx - dy;
    for (;;) {
        visit(x0, y0);
        if (x0 === x1 && y0 === y1) break;
        const e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}

if (typeof module !== 'undefined')
    module.exports = {LedMap, MapDraft, mapLinks, lineCells};
