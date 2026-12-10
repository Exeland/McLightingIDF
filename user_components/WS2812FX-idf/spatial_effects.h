#ifndef WS2812FX_SPATIAL_EFFECTS_H
#define WS2812FX_SPATIAL_EFFECTS_H

#include <stdint.h>

namespace spatial_fx {
enum class Effect : uint8_t { Vertical, Horizontal, Diagonal, Radial, Rotation, Noise,
                              Fire, Aurora, Ocean, Sunset, Plasma, Rings, Spiral, Scanner };

inline uint16_t interval(uint8_t speed, uint16_t frame_time, uint16_t minimum)
{
    const uint32_t rate = (speed >> 2) + 2U;
    const uint32_t delay = (uint32_t(frame_time) * 65U + rate / 2U) / rate;
    return delay < minimum ? minimum : delay;
}

inline uint32_t isqrt(uint32_t n)
{
    uint32_t root = 0, bit = 1U << 30;
    while (bit > n) bit >>= 2;
    while (bit) {
        if (n >= root + bit) {
            n -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
        bit >>= 2;
    }
    return root;
}

struct Frame {
    Effect effect;
    uint8_t phase;
    uint8_t axes;
    uint16_t w, h, scale;
    uint32_t primary;

    Frame(Effect kind, uint8_t p, uint16_t width, uint16_t height, uint32_t color = 0)
        : effect(kind), phase(p), axes((width > 1) + (height > 1)),
          w(width - 1), h(height - 1), scale(0), primary(color)
    {
        if (effect == Effect::Radial || effect == Effect::Rings || effect == Effect::Spiral)
            scale = isqrt((uint32_t(w) * w + uint32_t(h) * h) * 256U);
        else if (effect == Effect::Noise)
            scale = w > h ? w : h ? h : 1;
    }
};

inline uint8_t hash(uint32_t x, uint32_t y, uint32_t z)
{
    uint32_t v = (x + 1U) * 0x9E3779B1U ^ (y + 1U) * 0x85EBCA77U ^ (z + 1U) * 0xC2B2AE3DU;
    v ^= v >> 16;
    v *= 0x7FEB352DU;
    v ^= v >> 15;
    v *= 0x846CA68BU;
    v ^= v >> 16;
    return v >> 24;
}

inline uint8_t lerp(uint8_t a, uint8_t b, uint8_t fraction)
{
    return ((256U - fraction) * a + fraction * b + 128U) / 256U;
}

inline uint8_t layer(uint16_t x, uint16_t y, uint8_t z, uint32_t y_mask = UINT32_MAX)
{
    const uint32_t ix = x >> 8, iy = y >> 8;
    const uint32_t next_y = (iy + 1U) & y_mask;
    const auto fx = uint8_t(x), fy = uint8_t(y);
    return lerp(lerp(hash(ix, iy, z), hash(ix + 1U, iy, z), fx),
                lerp(hash(ix, next_y, z), hash(ix + 1U, next_y, z), fx), fy);
}

inline uint32_t normalized(uint8_t value, uint16_t extent, uint16_t span)
{
    return extent ? uint32_t(span) * value / extent : 0U;
}

inline uint32_t radius(const Frame &f, int32_t dx, int32_t dy, uint16_t span)
{
    return f.scale ? span * isqrt(uint32_t(dx * dx + dy * dy) * 256U) / f.scale : 0U;
}

inline uint8_t angle(int32_t dx, int32_t dy)
{
    if (!dx && !dy) return 0;
    const int32_t ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    const int32_t a = ax >= ay ? 32 * ay / ax : 64 - 32 * ax / ay;
    return dx < 0 ? (dy < 0 ? 128 + a : 128 - a) : (dy < 0 ? 256 - a : a);
}

inline uint8_t index(const Frame &f, uint8_t x, uint8_t y)
{
    if (f.effect == Effect::Noise) {
        const uint16_t xq = 768U * x / f.scale, yq = 768U * y / f.scale;
        const uint16_t zq = 4U * f.phase;
        const uint8_t z = zq >> 8;
        return lerp(layer(xq, yq, z), layer(xq, yq, (z + 1U) % 4U), uint8_t(zq));
    }
    int32_t base = 0;
    if (f.effect == Effect::Radial || f.effect == Effect::Rotation) {
        const int32_t dx = 2 * int32_t(x) - f.w, dy = 2 * int32_t(y) - f.h;
        base = f.effect == Effect::Radial ? radius(f, dx, dy, 192) : angle(dx, dy);
    } else {
        const uint32_t u = normalized(x, f.w, 192);
        const uint32_t v = normalized(y, f.h, 192);
        base = f.effect == Effect::Vertical ? v : f.effect == Effect::Horizontal ? u :
               f.axes ? (u + v) / f.axes : 0U;
    }
    return uint8_t(base - f.phase);
}
}

#endif
