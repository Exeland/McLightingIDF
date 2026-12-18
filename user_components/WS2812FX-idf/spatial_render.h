#ifndef WS2812FX_SPATIAL_RENDER_H
#define WS2812FX_SPATIAL_RENDER_H

#include <stdint.h>

enum class SpatialSource : uint8_t { Auto, User, Virtual };

struct SpatialFrame {
    using Lookup = bool (*)(const SpatialFrame &, uint16_t, uint8_t &, uint8_t &);

    const void *snapshot;
    Lookup lookup;
    uint16_t count, width, height;
    SpatialSource source;

    bool position(uint16_t index, uint8_t &x, uint8_t &y) const
    {
        return lookup && index < count && lookup(*this, index, x, y);
    }

    // Inclusive fixed-point range 0..65535. A collapsed axis maps to 0.
    static uint16_t normalize(uint8_t coordinate, uint16_t extent)
    {
        return extent > 1 ? uint32_t(coordinate) * 65535U / (extent - 1U) : 0;
    }
};

template<class Pixel>
class SpatialRenderer {
public:
    using Acquire = bool (*)(uint16_t count, SpatialFrame &);
    // A logical color depends only on coordinates and the common frame phase
    // supplied in context. All physical LEDs in a cell receive that color.
    using Color = Pixel (*)(const SpatialFrame &, uint8_t, uint8_t, const void *);

    void setSource(Acquire acquire) { acquire_ = acquire; }
    void beginFrame() { open_ = true; attempted_ = available_ = false; }
    void endFrame() { open_ = false; }

    const SpatialFrame *acquire(uint16_t count)
    {
        if (!open_ || !count) return nullptr;
        if (!attempted_) {
            attempted_ = true;
            available_ = acquire_ && acquire_(count, frame_) && frame_.lookup && frame_.width && frame_.height;
        }
        return available_ && frame_.count == count ? &frame_ : nullptr;
    }

    bool render(Pixel *pixels, uint16_t count, Color color, const void *context)
    {
        return render(pixels, count, 0, count, color, context);
    }

    bool render(Pixel *pixels, uint16_t count, uint16_t first, uint16_t last,
                Color color, const void *context, bool *changed = nullptr)
    {
        if (!pixels || !color || first >= last || last > count || !acquire(count)) return false;
        for (uint16_t i = first; i < last; ++i) {
            uint8_t x, y;
            const Pixel next = frame_.position(i, x, y) ? color(frame_, x, y, context) : Pixel::Black;
            if (changed && (next.r != pixels[i].r || next.g != pixels[i].g || next.b != pixels[i].b)) *changed = true;
            pixels[i] = next;
        }
        return true;
    }

private:
    SpatialFrame frame_{};
    Acquire acquire_ = nullptr;
    bool open_ = false, attempted_ = false, available_ = false;
};

#endif
