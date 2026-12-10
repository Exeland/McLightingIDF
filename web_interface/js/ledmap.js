'use strict';

const LedMap = (() => {
    const max = 128;
    const integer = (n, low, high) => Number.isInteger(n) && n >= low && n <= high;
    const dimensions = (width, height) => integer(width, 1, 256) && integer(height, 1, 256);
    const size = count => 8 + 2 * count + Math.ceil(count / 8);
    const empty = (count, width = Math.min(count, 16), height = Math.ceil(count / width)) =>
        ({width, height, points:Array(count).fill(null)});
    function encode({width, height, points}) {
        const count = points.length;
        if (!integer(count, 1, max) || !dimensions(width, height)) throw new Error('map_invalid');
        const data = new Uint8Array(size(count)), header = new DataView(data.buffer);
        [1, count, width, height].forEach((value, i) => header.setUint16(i * 2, value, true));
        points.forEach((point, i) => {
            if (!point) return;
            const [x,y] = point;
            if (!integer(x, 0, width - 1) || !integer(y, 0, height - 1)) throw new Error('map_invalid');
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
    const same = (a,b) => !!a && !!b && a.length === b.length && a.every((value,i) => value === b[i]);
    return {max, integer, dimensions, size, empty, encode, decode, generate, same};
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

class MapCanvas {
    constructor(canvas, signal, hooks) {
        this.canvas = canvas;
        this.context = canvas.getContext('2d');
        this.hooks = hooks;
        this.zoom = 1;
        this.offset = [0,0];
        this.map = null;
        this.identified = -1;
        this.hover = null;
        this.pointers = new Map();
        this.pinch = null;
        this.pan = null;
        this.stroke = false;
        this.tail = false;                  /* fingers still down right after a pinch */
        this.resize = new ResizeObserver(() => this.draw());
        this.resize.observe(canvas);
        signal.addEventListener('abort', () => this.resize.disconnect(), {once:true});
        canvas.addEventListener('contextmenu', event => event.preventDefault(), {signal});
        canvas.addEventListener('pointerdown', event => {
            canvas.setPointerCapture(event.pointerId);
            this.pointers.set(event.pointerId, {x:event.clientX, y:event.clientY});
            if (this.pointers.size === 2) {         /* transition to pinch: never lets the gesture draw or erase */
                if (this.stroke) hooks.cancel();
                this.stroke = false;
                this.pan = null;
                const [a,b] = [...this.pointers.values()];
                this.pinch = {d:Math.hypot(a.x-b.x,a.y-b.y), zoom:this.zoom,
                              mid:{x:(a.x+b.x)/2,y:(a.y+b.y)/2}};
                this.tail = true;
                this.draw();
                return;
            }
            if (this.tail) return;
            if (event.button === 1 || hooks.handOn()) {
                this.hover = null;
                this.pan = {x:event.clientX, y:event.clientY, offset:[...this.offset]};
                return;
            }
            const cell = this.cellAt(event);
            if (!cell || this.pinch) return;
            if (event.button === 0 && hooks.selecting()) {
                this.pickPointer = event.pointerId;
                return;
            }
            if (event.button === 2) this.stroke = hooks.begin(cell, true);
            else if (event.button === 0)
                this.stroke = hooks.begin(cell, hooks.eraseTool());
            if (this.stroke) this.draw();
        }, {signal});
        canvas.addEventListener('pointermove', event => {
            if (this.pointers.has(event.pointerId))
                this.pointers.set(event.pointerId, {x:event.clientX, y:event.clientY});
            const cell = this.cellAt(event);
            if (this.pinch) {
                if (this.pointers.size >= 2) {
                    const [a,b] = [...this.pointers.values()];
                    this.applyPinch(Math.hypot(a.x-b.x,a.y-b.y), {x:(a.x+b.x)/2,y:(a.y+b.y)/2});
                }
                this.hover = null;
                this.draw();
                return;
            }
            if (this.pan) {
                this.offset = [this.pan.offset[0] + event.clientX - this.pan.x,
                               this.pan.offset[1] + event.clientY - this.pan.y];
                this.draw();
                return;
            }
            if (this.stroke && this.pointers.has(event.pointerId)) {
                if (cell) hooks.cell(cell);
                return;
            }
            const hover = hooks.handOn() || this.tail ? null : cell;
            if (String(hover) === String(this.hover)) return;
            this.hover = hover;
            this.draw();
        }, {signal});
        const release = event => {
            if (!this.pointers.delete(event.pointerId)) return;
            if (this.pickPointer === event.pointerId) {
                const cell = !this.tail && event.type === 'pointerup' && this.cellAt(event);
                if (cell) hooks.pick(cell);
                this.pickPointer = undefined;
            }
            if (this.pointers.size < 2) this.pinch = null;
            this.tail = this.pointers.size > 0;
            if (this.pan && this.pointers.size === 0) this.pan = null;
            if (this.stroke && this.pointers.size === 0) {
                this.stroke = false;
                if (event.type !== 'pointerup') {
                    hooks.cancel();
                    return;
                }
                const cell = event.type === 'pointerup' && this.cellAt(event);
                if (cell) hooks.cell(cell);
                hooks.end();
            }
        };
        canvas.addEventListener('pointerup', release, {signal});
        canvas.addEventListener('pointercancel', release, {signal});
        canvas.addEventListener('lostpointercapture', release, {signal});
        canvas.addEventListener('pointerleave', () => {
            if (!this.stroke && !this.pan && !this.pinch) { this.hover = null; this.draw(); }
        }, {signal});
        canvas.addEventListener('wheel', event => {
            event.preventDefault();
            if (this.pointers.size) return;
            this.setZoom(this.zoom * (event.deltaY < 0 ? 1.15 : 1 / 1.15),
                         {x:event.clientX,y:event.clientY});
        }, {signal, passive:false});
    }
    applyPinch(distance, mid) {
        if (!this.pinch.d || !distance) return;
        this.setZoom(this.pinch.zoom * distance / this.pinch.d, mid, this.pinch.mid);
        this.pinch.mid = mid;
    }
    setZoom(value, anchor, previous = anchor) {
        if (!this.map) return;
        const box = this.canvas.getBoundingClientRect();
        const x = box.left + box.width / 2, y = box.top + box.height / 2;
        const zoom = Math.max(.5, Math.min(8,value));
        const ratio = zoom / this.zoom;
        const oldAnchor = previous || {x,y}, newAnchor = anchor || {x,y};
        this.offset = [
            newAnchor.x - x + (x + this.offset[0] - oldAnchor.x) * ratio,
            newAnchor.y - y + (y + this.offset[1] - oldAnchor.y) * ratio
        ];
        this.zoom = zoom;
        this.hooks.zoomChanged(zoom);
        if (!this.pinch) this.draw();
    }
    fit() {
        this.offset = [0,0];
        this.setZoom(1);
    }
    cellAt(event) {
        if (!this.map) return null;
        const box = this.canvas.getBoundingClientRect();
        const x = Math.floor((event.clientX - box.left - this.left) / this.cell);
        const y = Math.floor((event.clientY - box.top - this.top) / this.cell);
        return x >= 0 && x < this.map.width && y >= 0 && y < this.map.height ? [x,y] : null;
    }
    layout() {
        const {canvas} = this;
        const {width:w, height:h} = canvas.getBoundingClientRect();
        if (!w || !h) return;
        const ratio = Math.min(window.devicePixelRatio || 1, 2);
        if (canvas.width !== Math.round(w * ratio)) canvas.width = Math.round(w * ratio);
        if (canvas.height !== Math.round(h * ratio)) canvas.height = Math.round(h * ratio);
        this.context.setTransform(ratio,0,0,ratio,0,0);
        this.viewport = [w,h];
        const map = this.map;
        const cell = this.cell = Math.min((w - 12) / map.width,(h - 12) / map.height) * this.zoom;
        const limit = (extent, viewport) => Math.max(0, (extent - viewport) / 2 + 12);
        this.offset = this.offset.map((v,i) => {
            const bound = i ? limit(map.height * cell,h) : limit(map.width * cell,w);
            return Math.max(-bound,Math.min(bound,v));
        });
        this.left = (w - map.width * cell) / 2 + this.offset[0];
        this.top = (h - map.height * cell) / 2 + this.offset[1];
    }
    draw() {
        const {canvas, context:c, map} = this;
        const {width:w, height:h} = canvas.getBoundingClientRect();
        if (!w || !h) return;
        if (!map) {
            const ratio = Math.min(window.devicePixelRatio || 1, 2);
            if (canvas.width !== Math.round(w * ratio)) canvas.width = Math.round(w * ratio);
            if (canvas.height !== Math.round(h * ratio)) canvas.height = Math.round(h * ratio);
            c.setTransform(ratio,0,0,ratio,0,0);
            c.fillStyle = '#08263a'; c.fillRect(0,0,w,h);
            return;
        }
        this.layout();
        const cell = this.cell, left = this.left, top = this.top;
        c.fillStyle = '#08263a'; c.fillRect(0,0,w,h);
        const step = Math.max(1,Math.ceil(4 / cell));
        c.beginPath(); c.strokeStyle = '#34586a'; c.lineWidth = 0.65;
        for (let x = 0; x <= map.width; x += step) {
            c.moveTo(left + x * cell,top); c.lineTo(left + x * cell,top + map.height * cell);
        }
        for (let y = 0; y <= map.height; y += step) {
            c.moveTo(left,top + y * cell); c.lineTo(left + map.width * cell,top + y * cell);
        }
        c.stroke();
        if (this.pickedCell) {
            const [x,y] = this.pickedCell;
            c.strokeStyle = '#fff';
            c.lineWidth = 2;
            c.strokeRect(left + x * cell, top + y * cell, cell, cell);
        }
        if (this.hooks.linesOn() && cell > 7) {          /* sequential wiring, broken at numbering gaps */
            c.beginPath(); c.strokeStyle = 'rgba(64,230,229,.35)'; c.lineWidth = 1.2;
            for (const [a,b] of mapLinks(map.points)) {
                c.moveTo(left + (a[0] + .5) * cell, top + (a[1] + .5) * cell);
                c.lineTo(left + (b[0] + .5) * cell, top + (b[1] + .5) * cell);
            }
            c.stroke();
        }
        const groups = new Map();                        /* coordinate -> indices sharing it */
        map.points.forEach((point,i) => {
            if (!point) return;
            const key = point[0] + ',' + point[1];
            (groups.get(key) ?? groups.set(key,[]).get(key)).push(i);
        });
        const radius = Math.max(1.2,Math.min(11,cell * .26));
        for (const indices of groups.values()) {
            const first = indices[0], point = map.points[first];
            const px = left + (point[0] + .5) * cell, py = top + (point[1] + .5) * cell;
            const identified = indices.includes(this.identified);
            c.beginPath();
            c.fillStyle = identified ? '#ffd65e' : '#40e6e5';
            c.arc(px,py,radius,0,Math.PI * 2); c.fill();
            if (identified && cell >= 10) {
                c.beginPath(); c.strokeStyle = '#ffd65e'; c.lineWidth = 1;
                c.arc(px,py,radius + 2,0,Math.PI * 2); c.stroke();
            }
            const number = String(first + 1);
            const font = Math.min(12,Math.floor(radius * 3 / number.length));
            if (cell >= 17 && font >= 8) {
                c.fillStyle = '#04222b';
                c.font = `bold ${font}px system-ui`;
                c.textAlign = 'center'; c.textBaseline = 'middle';
                c.fillText(number,px,py + .5);
            }
            if (indices.length > 1 && cell >= 32) {
                c.fillStyle = '#ffb49d'; c.font = 'bold 9px system-ui';
                c.textAlign = 'right'; c.textBaseline = 'top';
                c.fillText('×' + indices.length,left + (point[0] + 1) * cell - 1,top + point[1] * cell + 1);
            } else if (indices.length > 1 && cell >= 10) {
                c.beginPath(); c.fillStyle = '#ffb49d';
                c.arc(px + radius,py - radius,2,0,Math.PI * 2); c.fill();
            }
        }
        if (this.hover && !this.hooks.handOn() && !this.stroke && !this.pinch && !this.pan) {
            const [hx,hy] = this.hover;
            const px = left + hx * cell, py = top + hy * cell;
            const erasing = this.hooks.hoverErase();
            c.strokeStyle = erasing ? '#ff8c69' : '#fff'; c.lineWidth = 1.5;
            c.strokeRect(px + .5,py + .5,cell - 1,cell - 1);
            const next = this.hooks.nextNumber();
            if (!erasing && next && !map.points.some(p => p && p[0] === hx && p[1] === hy)) {
                c.fillStyle = '#fff'; c.font = '11px system-ui';
                c.textAlign = 'left'; c.textBaseline = 'bottom';
                c.fillText('→ ' + next,px + 3,py - 3);
            }
        }
    }
}

class MapHttp {
    constructor(signal) { this.signal = signal; }
    request(path, options = {}) { return apiRequest(path,{signal:this.signal,...options}); }
    async json(path, options) { return JSON.parse(await this.request(path,options)); }
    status() { return this.json('ledidentify.json'); }
    info() { return this.json('ledmap.json'); }
    async binary() { return new Uint8Array(await this.request('ledmap.bin',{responseType:'arraybuffer'})); }
    store(data) { return this.json('ledmap.bin',{method:'POST',body:data,headers:{'Content-Type':'application/octet-stream'}}); }
    remove() { return this.json('ledmap.bin',{method:'DELETE'}); }
    async identify(action, index) {
        const uri = 'ledidentify/' + action + (action === 'select' ? '?index=' + index + '&brightness=64' : '');
        let id;
        for (let attempt = 0; attempt < 5; attempt++) {
            try {
                const result = await this.json(uri,{method:'POST'});
                if (result.result !== 'ok') throw new Error('map_identify_error');
                id = result.command_id;
                break;
            } catch (error) {
                if (error.status === 504) { id = JSON.parse(error.response).command_id; break; }
                if (action !== 'stop' || error.status !== 503 || attempt === 4) throw error;
                await new Promise(resolve => setTimeout(resolve,200));
            }
        }
        if (!Number.isInteger(id) || id < 1) throw new Error('map_identify_error');
        for (let i = 0; i < 10; i++) {
            const state = await this.status();
            if (state.last_id === id && state.last_result === 'ok' && !state.pending) {
                const expected = action === 'stop' ? 'normal' : action === 'select' ? 'selected' : 'blackout';
                if (state.state !== expected || !state.output_valid || (action === 'select' && state.index !== index))
                    throw new Error('map_identify_error');
                return state;
            }
            if (state.pending_id !== id || !state.pending) break;
            await new Promise(resolve => setTimeout(resolve,200));
        }
        throw new Error('map_identify_error');
    }
}

class MapIdentify {
    constructor(http, render, failure) {
        this.http = http; this.render = render; this.failure = failure;
        this.enabled = false; this.touched = false;
        http.signal?.addEventListener('abort', () => {
            this.enabled = false; this.next = undefined; clearTimeout(this.timer);
        }, {once:true});
    }
    queue(action, index) {
        this.next = {action,index};
        if (!this.running) this.running = this.drain();
        return this.running;
    }
    async drain() {
        let ok = true;
        while (this.next) {
            const {action,index} = this.next;
            this.next = undefined;
            clearTimeout(this.timer);
            try {
                if (action === 'refresh') {
                    const state = await this.http.status();
                    if (!this.enabled || this.next) continue;
                    if (state.state !== 'selected' && state.state !== 'blackout') {
                        this.enabled = this.touched = false;
                        this.render(state);
                        continue;
                    }
                    this.next = state.state === 'blackout' ? {action:'blackout'} : {action:'select',index:state.index};
                    continue;
                }
                const state = await this.http.identify(action,index);
                if (action === 'stop') this.touched = false;
                if (this.enabled || action === 'stop') this.render(state);
                if (this.enabled && action === 'start' && !this.next) {
                    this.next = {action:'select', index:this.desired};
                } else if (this.enabled && action !== 'stop') {
                    this.timer = setTimeout(() => this.queue('refresh'), 15000);
                }
            } catch (error) {
                ok = false;
                this.enabled = false;
                this.next = undefined;
                if (action !== 'stop') {
                    try {
                        const state = await this.http.identify('stop');
                        this.touched = false;
                        this.render(state);
                    } catch (_) { this.render(null); }
                } else this.render(null);
                this.failure(error);
            }
        }
        this.running = undefined;
        return ok;
    }
    async start(index) {
        this.enabled = true; this.touched = true;
        this.desired = index;
        return this.queue('start',index);
    }
    select(index) {
        this.desired = index;
        if (this.enabled) this.queue('select',index);
    }
    blackout() { if (this.enabled) this.queue('blackout'); }
    async stop() {
        this.enabled = false;
        clearTimeout(this.timer);
        if (this.touched) return this.queue('stop');
        this.next = undefined;
        return true;
    }
}

if (typeof module !== 'undefined') module.exports = {LedMap, MapDraft, mapLinks, lineCells, MapHttp, MapIdentify};

function load() {
    openLedMap();
    return false;
}

function openLedMap() {
    const root = _('ledMapView');
    if (!root.hidden) return;
    const scope = new AbortController(), {signal} = scope, http = new MapHttp(signal);
    root.replaceChildren(_('ledMapTemplate').content.cloneNode(true));
    const get = selector => root.querySelector(selector);
    const input = name => get('[name="' + name + '"]');
    const action = name => get('[data-action="' + name + '"]');
    const output = role => get('[data-role="' + role + '"]');
    const fields = get('fieldset'), dialog = get('dialog');
    for (const el of root.querySelectorAll('[data-text]')) el.textContent = lang(el.dataset.text);
    for (const el of root.querySelectorAll('[data-title]')) {
        el.title = lang(el.dataset.title); el.setAttribute('aria-label',el.title);
    }
    action('back').setAttribute('aria-label',lang('map_back'));
    _('menuList').hidden = _('logoutSlot').hidden = true;
    root.hidden = false;
    action('back').focus();
    let draft, saved, baseline, count, stored, preview;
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
    function render() {
        fields.disabled = busy || !draft || !count;
        for (const el of root.querySelectorAll('[data-needs-map]')) el.disabled = busy || !draft || !count;
        for (const el of root.querySelectorAll('[data-tool]')) el.setAttribute('aria-pressed',String(el.dataset.tool === tool));
        action('lines').setAttribute('aria-pressed',String(lines));
        action('undo').disabled = busy || !!preview || !draft?.canUndo();
        action('redo').disabled = busy || !!preview || !draft?.canRedo();
        action('delete').disabled = busy || !count || stored !== 'present';
        action('read').disabled = action('back').disabled = action('cancel').disabled = busy;
        canvas.map = preview || draft;
        if (pickedCell && (!draft || pickedCell[0] >= draft.width || pickedCell[1] >= draft.height)) pickedCell = null;
        canvas.pickedCell = !preview ? pickedCell : null;
        updateZoom(canvas.zoom);
        renderCell();
        canvas.draw();
        const dirty = changed();
        output('draft').textContent = dirty ? lang('map_dirty') : '';
        output('draft').hidden = !dirty;
        if (dirty) addEventListener('beforeunload', guardNavigation, {signal});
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
    async function read() {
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
        baseline = LedMap.encode(draft.map());
        selected = 0; pickedCell = null; cellIndex = undefined; preview = null;
        input('genWidth').value = Math.min(count,16);
        input('genHeight').value = Math.ceil(count / Math.min(count,16));
        showMessage('connected');
        notice(valid ? 'map_loaded' : stored === 'absent' ? 'map_absent' : 'map_incompatible');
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
        busy = true; render();
        await identify.stop();
        scope.abort();
        redirect('settings.html');
    }
    function leave() {
        if (!changed()) { close(); return; }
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
    function exportBinary() {
        const url = URL.createObjectURL(new Blob([LedMap.encode(draft.map())],{type:'application/octet-stream'}));
        const link = element('a'); link.href = url; link.download = 'ledmap.bin'; link.click();
        setTimeout(() => URL.revokeObjectURL(url),1000);
    }
    async function copy() {
        const text = JSON.stringify({version:1,count,...draft.map()},null,2);
        try { await navigator.clipboard.writeText(text); notice('map_copied'); }
        catch (_) {
            const target = input('json'); target.hidden = false; target.value = text; target.focus(); target.select();
            if (document.execCommand?.('copy')) notice('map_copied'); else notice('map_copy_manual');
        }
    }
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
        'leave-save':async () => { dialog.close(); if (await run(saveMap)) await close(); },
        'leave-discard':() => { dialog.close(); close(); }, 'leave-cancel':() => dialog.close(),
        save:() => run(saveMap),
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
        import:() => input('import').click(), export:exportBinary, copy,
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
        if (!file) return;
        run(async () => {
            if (file.size > LedMap.size(LedMap.max)) throw new Error('map_invalid_length');
            const imported = LedMap.decode(new Uint8Array(await file.arrayBuffer()));
            if (imported.points.length !== count) throw new Error('map_import_count');
            if ((changed() || draft.points.some(Boolean)) && !confirm(lang('map_replace_question'))) return;
            draft.applyGenerate(imported);
            preview = null; notice('map_import_ready');
        });
    },{signal});
    function guardNavigation(event) {
        if (!changed()) return;
        event.preventDefault();
        event.returnValue = '';
    }
    addEventListener('pageshow', event => { if (event.persisted) location.reload(); });
    addEventListener('pagehide', () => {
        if (identify.touched) navigator.sendBeacon?.('ledidentify/stop');
        scope.abort();
    },{signal});
    addEventListener('offline', () => { if (identify.touched) identify.stop(); showMessage('disconnected'); },{signal});
    updateOrders();
    run(read);
}
