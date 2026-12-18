'use strict';

const cameraRegistrationLimits = Object.freeze({
    levels:4, referenceSize:480, displacement:32, refine:2, samples:320000,
    minNcc:0.72, minTexture:2, minPeakGap:0.015, minFineGap:0.00015,
    minOverlap:0.7, minSamples:36, yieldMs:10, consecutiveFailures:3, cellCoverage:0.75
});

function cameraRegistrationPause(signal) {
    let lastYield = performance.now();
    const active = () => {
        if (signal?.aborted) throw new Error('camera_scan_cancelled');
    };
    return () => {
        active();
        if (performance.now() - lastYield < cameraRegistrationLimits.yieldMs) return null;
        return new Promise(resolve => setTimeout(resolve, 0)).then(() => {
            active();
            lastYield = performance.now();
        });
    };
}

class CameraRegistration {
    constructor(reference, width, height, brightnessScale = 1) {
        this.width = width;
        this.height = height;
        this.brightnessScale = brightnessScale;
        this.range = Math.max(1, Math.round(Math.min(width, height) *
            cameraRegistrationLimits.displacement / cameraRegistrationLimits.referenceSize));
        this.reference = this.levels(reference);
        this.current = this.levels(reference);
        this.current[0] = {...this.current[0], pixels:null};
        const radius = Math.max(cameraRegistrationLimits.refine, Math.ceil(this.range / 8));
        this.scores = new Float64Array((2 * radius + 1) ** 2);
    }

    levels(pixels) {
        let {width, height} = this;
        const levels = [{pixels, width, height}];
        for (let i = 1; i < cameraRegistrationLimits.levels; i++) {
            width = Math.ceil(width / 2);
            height = Math.ceil(height / 2);
            levels.push({pixels:new pixels.constructor(width * height), width, height});
        }
        return levels;
    }

    async fill(levels, pause) {
        for (let level = 1; level < levels.length; level++) {
            const previous = levels[level - 1], current = levels[level];
            for (let y = 0; y < current.height; y++) {
                const top = 2 * y * previous.width;
                const bottom = Math.min(2 * y + 1, previous.height - 1) * previous.width;
                for (let x = 0; x < current.width; x++) {
                    const left = 2 * x, right = Math.min(left + 1, previous.width - 1);
                    current.pixels[y * current.width + x] =
                        (previous.pixels[top + left] + previous.pixels[top + right] +
                            previous.pixels[bottom + left] + previous.pixels[bottom + right]) / 4;
                }
                if ((y & 15) === 0) {
                    const waiting = pause();
                    if (waiting) await waiting;
                }
            }
        }
    }

    async prepare(signal) {
        if (!this.prepared) {
            await this.fill(this.reference, cameraRegistrationPause(signal));
            this.prepared = true;
        }
    }

    async align(pixels, signal) {
        const started = performance.now(), limits = cameraRegistrationLimits;
        const pause = cameraRegistrationPause(signal);
        const result = {ok:false, dx:0, dy:0, ncc:null, texture:0, gap:null, fineGap:null, overlap:0};
        const done = reason => ({...result, ok:!reason, reason, ms:performance.now() - started});
        const opening = pause();
        if (opening) await opening;
        await this.prepare(signal);
        this.current[0].pixels = pixels;
        try {
            await this.fill(this.current, pause);
            for (let level = this.reference.length - 1; level >= 0; level--) {
                const a = this.reference[level], b = this.current[level];
                const limit = Math.ceil(this.range / (2 ** level));
                const margin = Math.ceil(limit * 1.25);
                const area = (a.width - 2 * margin) * (a.height - 2 * margin);
                if (a.width <= 2 * margin || a.height <= 2 * margin || area < limits.minSamples)
                    return done('coverage');
                const stride = Math.max(1, Math.ceil(Math.sqrt(area / limits.samples)));
                const coarse = level === this.reference.length - 1;
                const radius = coarse ? limit : limits.refine;
                const cx = 2 * result.dx, cy = 2 * result.dy;
                const left = Math.max(-limit, cx - radius), right = Math.min(limit, cx + radius);
                const top = Math.max(-limit, cy - radius), bottom = Math.min(limit, cy + radius);
                const span = right - left + 1;
                let best = -Infinity, bestX = 0, bestY = 0, bestTexture = 0;
                for (let dy = top; dy <= bottom; dy++) {
                    for (let dx = left; dx <= right; dx++) {
                        const score = this.score(a, b.pixels, dx, dy, margin, stride);
                        this.scores[(dy - top) * span + dx - left] = score;
                        if (score > best) { best = score; bestX = dx; bestY = dy; bestTexture = this.texture; }
                        const waiting = pause();
                        if (waiting) await waiting;
                    }
                }
                if (!Number.isFinite(best)) return done('texture');
                result.dx = bestX;
                result.dy = bestY;
                result.ncc = best;
                result.texture = bestTexture;
                if (coarse) {
                    let competitor = -Infinity;
                    const scoreAt = (x, y) => this.scores[(y - top) * span + x - left];
                    for (let dy = top; dy <= bottom; dy++) {
                        for (let dx = left; dx <= right; dx++) {
                            if (Math.max(Math.abs(dx - bestX), Math.abs(dy - bestY)) <= 1) continue;
                            const score = scoreAt(dx, dy);
                            if (score <= competitor) continue;
                            let local = true;
                            for (let y = Math.max(top, dy - 1); y <= Math.min(bottom, dy + 1); y++)
                                for (let x = Math.max(left, dx - 1); x <= Math.min(right, dx + 1); x++)
                                    if (scoreAt(x, y) > score) local = false;
                            if (local) competitor = score;
                        }
                    }
                    result.gap = Number.isFinite(competitor) ? best - competitor : null;
                } else if (level === 0 && Math.max(Math.abs(bestX), Math.abs(bestY)) < this.range) {
                    // Nearly equal adjacent offsets can describe the same peak. Test
                    // curvature along both axes, including across the refinement edge.
                    const around = (x, y) => x >= left && x <= right && y >= top && y <= bottom
                        ? this.scores[(y - top) * span + x - left]
                        : this.score(a, b.pixels, x, y, margin, stride);
                    const horizontal = best - (around(bestX - 1, bestY) + around(bestX + 1, bestY)) / 2;
                    const vertical = best - (around(bestX, bestY - 1) + around(bestX, bestY + 1)) / 2;
                    result.fineGap = Number.isFinite(Math.min(horizontal, vertical)) ? Math.min(horizontal, vertical) : null;
                }
            }
            const closing = pause();
            if (closing) await closing;
            result.overlap = (1 - Math.abs(result.dx) / this.width) * (1 - Math.abs(result.dy) / this.height);
            if (Math.abs(result.dx) >= this.range || Math.abs(result.dy) >= this.range) return done('limit');
            if (result.overlap < limits.minOverlap) return done('coverage');
            if (result.ncc < limits.minNcc) return done('correlation');
            if ((result.gap !== null && result.gap < limits.minPeakGap) ||
                result.fineGap === null || result.fineGap < limits.minFineGap) return done('ambiguous');
            return done(null);
        } finally { this.current[0].pixels = null; }
    }

    score(reference, current, dx, dy, margin, stride) {
        const {pixels, width, height} = reference;
        let a = 0, b = 0, aa = 0, bb = 0, ab = 0, n = 0;
        for (let y = margin; y < height - margin; y += stride) {
            const row = y * width, shifted = row + dy * width + dx;
            for (let x = margin; x < width - margin; x += stride) {
                const u = pixels[row + x], v = current[shifted + x];
                a += u; b += v; aa += u * u; bb += v * v; ab += u * v; n++;
            }
        }
        if (n < cameraRegistrationLimits.minSamples) return -Infinity;
        const varianceA = Math.max(0, aa - a * a / n), varianceB = Math.max(0, bb - b * b / n);
        this.texture = Math.sqrt(Math.min(varianceA, varianceB) / n) / this.brightnessScale;
        if (this.texture < cameraRegistrationLimits.minTexture) return -Infinity;
        return Math.max(-1, Math.min(1, (ab - a * b / n) / Math.sqrt(varianceA * varianceB)));
    }
}

if (typeof module !== 'undefined')
    module.exports = {CameraRegistration, cameraRegistrationLimits, cameraRegistrationPause};
