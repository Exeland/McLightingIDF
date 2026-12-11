'use strict';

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
