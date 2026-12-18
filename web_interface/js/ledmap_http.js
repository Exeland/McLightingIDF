'use strict';

class MapHttp {
    constructor(signal) { this.signal = signal; }
    request(path, options = {}) { return apiRequest(path,{signal:this.signal,...options}); }
    async json(path, options) { return JSON.parse(await this.request(path,options)); }
    status() { return this.json('ledidentify.json'); }
    info() { return this.json('ledmap.json'); }
    async binary() { return new Uint8Array(await this.request('ledmap.bin',{responseType:'arraybuffer'})); }
    store(data) { return this.json('ledmap.bin',{method:'POST',body:data,headers:{'Content-Type':'application/octet-stream'}}); }
    remove() { return this.json('ledmap.bin',{method:'DELETE'}); }
    async identify(action, index, illumination) {
        const brightness = illumination?.brightness ?? 64;
        const color = illumination?.color;
        const hex = rgb => rgb.toString(16).padStart(6, '0');
        const uri = 'ledidentify/' + action + (action === 'select' ? '?index=' + index +
            '&brightness=' + brightness + (color === undefined ? '' : '&color=' + hex(color)) : '');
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
                if (action === 'select' && color !== undefined) {
                    if (!Number.isInteger(state.brightness) || state.brightness <= 0 || state.brightness > brightness)
                        throw new Error('map_identify_error');
                    const channel = shift => Math.floor(((color >> shift) & 255) * state.brightness / 255);
                    const applied = (channel(16) << 16) | (channel(8) << 8) | channel(0);
                    if (!applied || state.color !== hex(applied)) throw new Error('map_identify_error');
                }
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

if (typeof module !== 'undefined')
    module.exports = {MapHttp, MapIdentify};
