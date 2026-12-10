#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "FX.h"

static uint32_t tick;
static uint32_t checksum;
static uint8_t brightness;
static unsigned frames;
static CRGB pixels[128];
static unsigned active_count;
static bool forbid_allocations;

extern "C" void *__real_malloc(size_t);
extern "C" void *__real_calloc(size_t, size_t);
extern "C" void *__real_realloc(void *, size_t);
extern "C" void *__wrap_malloc(size_t n) { assert(!forbid_allocations); return __real_malloc(n); }
extern "C" void *__wrap_calloc(size_t n, size_t s) { assert(!forbid_allocations); return __real_calloc(n,s); }
extern "C" void *__wrap_realloc(void *ptr, size_t n) { assert(!forbid_allocations); return __real_realloc(ptr,n); }

int64_t esp_timer_get_time() { return int64_t(tick) * 1000; }
void hal_setBrightness(uint8_t value) { brightness = value; }
void hal_show()
{
    ++frames;
    checksum = (checksum ^ brightness) * 16777619U;
    for (unsigned i = 0; i < active_count; ++i) {
        for (auto channel : {pixels[i].r, pixels[i].g, pixels[i].b})
            checksum = (checksum ^ channel) * 16777619U;
    }
}

#ifndef TEST_FX_BASELINE
static bool spatial_service(WS2812FX &effect)
{
    forbid_allocations = true;
    const bool success = effect.service();
    forbid_allocations = false;
    return success;
}

using spatial_fx::Effect;
struct Coord { uint8_t x, y; };
static Coord coords[8];
static uint16_t width, height;
static unsigned reads;
static bool unavailable;
static SpatialSource origin;

static bool acquire(uint16_t count, SpatialFrame &view)
{
    ++reads;
    if (unavailable) return false;
    view = {coords, [](const SpatialFrame &frame, uint16_t i, uint8_t &x, uint8_t &y) {
        if (i == frame.count - 1) return false;
        const auto &p = static_cast<const Coord *>(frame.snapshot)[i];
        x = p.x;
        y = p.y;
        return true;
    }, count, width, height, origin};
    return true;
}

static uint32_t reference_wheel(uint8_t index)
{
    const unsigned p = 255U - index;
    if (p < 85) return ((255U - p * 3U) << 16) | p * 3U;
    if (p < 170) return ((p - 85U) * 3U << 8) | (510U - p * 3U);
    return ((p - 170U) * 3U << 16) | ((765U - p * 3U) << 8);
}

static void check_pixel(unsigned i, uint32_t rgb)
{
    assert(pixels[i].r == (rgb >> 16) && pixels[i].g == ((rgb >> 8) & 255) && pixels[i].b == (rgb & 255));
}

static uint8_t reference_index(Effect kind, unsigned w, unsigned h, unsigned x, unsigned y, unsigned phase)
{
    using spatial_fx::hash;
    if (kind == Effect::Noise) {
        const unsigned d = w > h ? w : h ? h : 1;
        const unsigned xx = 768 * x / d, yy = 768 * y / d, zz = 4 * phase;
        const auto blend = [](int a, int b, unsigned q) {
            return int(std::floor(a + (b - a) * double(q % 256) / 256 + .5));
        };
        int slabs[2];
        for (unsigned z = 0; z < 2; ++z) {
            int rows[2];
            for (unsigned row = 0; row < 2; ++row) {
                rows[row] = blend(hash(xx / 256, yy / 256 + row, (zz / 256 + z) % 4),
                                  hash(xx / 256 + 1, yy / 256 + row, (zz / 256 + z) % 4), xx);
            }
            slabs[z] = blend(rows[0], rows[1], yy);
        }
        return blend(slabs[0], slabs[1], zz);
    }
    const int dx = 2 * int(x) - int(w), dy = 2 * int(y) - int(h);
    int base = 0;
    switch (kind) {
    case Effect::Vertical: base = h ? 192 * y / h : 0; break;
    case Effect::Horizontal: base = w ? 192 * x / w : 0; break;
    case Effect::Diagonal: {
        const unsigned axes = (w != 0) + (h != 0);
        if (axes) base = ((w ? 192 * x / w : 0) + (h ? 192 * y / h : 0)) / axes;
        break;
    }
    case Effect::Radial:
        if (w || h) base = 192 * int(16 * std::hypot(dx, dy)) / int(16 * std::hypot(w, h));
        break;
    case Effect::Rotation: {
        const int ax = std::abs(dx), ay = std::abs(dy);
        if (!ax && !ay) break;
        const int acute = ax >= ay ? 32 * ay / ax : 64 - 32 * ax / ay;
        base = dx < 0 ? 128 + (dy < 0 ? acute : -acute) : dy < 0 ? -acute : acute;
        break;
    }
    default: break;
    }
    return uint8_t(base - int(phase));
}

static void check_spatial_effects()
{
    static_assert(MODE_COUNT == 129, "effect registry");
    const unsigned speeds[] = {0,64,128,192,255};
    const unsigned delays[] = {748,83,44,30,23};
    unsigned last = UINT16_MAX;
    for (unsigned i = 0; i < 256; ++i) {
        const unsigned delay = spatial_fx::interval(i, FRAMETIME, MIN_SHOW_DELAY);
        assert(delay <= last && delay >= MIN_SHOW_DELAY);
        last = delay;
    }
    for (unsigned i = 0; i < 5; ++i)
        assert(spatial_fx::interval(speeds[i], FRAMETIME, MIN_SHOW_DELAY) == delays[i]);
    assert(spatial_fx::interval(255, 0, MIN_SHOW_DELAY) == MIN_SHOW_DELAY);
    assert(spatial_fx::interval(0, 1000, 15) == 32500);

    const unsigned vectors[][6] = {
        {1,1,0,0,0,3},{1,1,0,0,63,145},{1,1,0,0,64,147},{1,1,0,0,128,108},
        {1,1,0,0,192,150},{1,1,0,0,255,5},{4,2,0,0,0,3},{4,2,1,0,0,150},
        {4,2,2,1,31,216},{4,2,3,1,64,82},{4,2,3,1,255,133},{4,2,3,1,0,132},
        {256,256,255,255,128,9},{256,256,127,129,255,168},{8,1,3,0,19,158},{1,8,0,3,19,82}
    };
    for (const auto &v : vectors)
        assert(spatial_fx::index({Effect::Noise, uint8_t(v[4]), uint16_t(v[0]), uint16_t(v[1])}, v[2], v[3]) == v[5]);
    for (uint8_t y = 0; y < 2; ++y) {
        for (uint8_t x = 0; x < 4; ++x) {
            assert(spatial_fx::index({Effect::Horizontal, 0, 4, 2}, x, y) == 64 * x);
            assert(spatial_fx::index({Effect::Vertical, 0, 4, 2}, x, y) == 192 * y);
            assert(spatial_fx::index({Effect::Diagonal, 0, 4, 2}, x, y) == 32 * x + 96 * y);
        }
    }
    const spatial_fx::Frame radial(Effect::Radial, 0, 5, 5);
    const spatial_fx::Frame rotation(Effect::Rotation, 0, 5, 5);
    assert(spatial_fx::index(radial, 2, 2) == 0);
    for (uint8_t edge : {0, 4}) {
        assert(spatial_fx::index(radial, edge, 0) == 192);
        assert(spatial_fx::index(radial, edge, 4) == 192);
    }
    assert(spatial_fx::index(rotation, 4, 2) == 0 && spatial_fx::index(rotation, 2, 4) == 64);
    assert(spatial_fx::index(rotation, 0, 2) == 128 && spatial_fx::index(rotation, 2, 0) == 192);

    const uint16_t shapes[][2] = {{1,1},{1,8},{8,1},{4,2},{5,5},{5,3},{256,256}};
    active_count = 8;
    for (const auto &shape : shapes) {
        width = shape[0]; height = shape[1];
        const uint8_t w = width - 1, h = height - 1;
        coords[0] = {0,0}; coords[1] = {w,h}; coords[2] = {uint8_t(w/2),uint8_t(h/2)};
        coords[3] = {w,0}; coords[4] = {0,h}; coords[5] = coords[2];
        coords[6] = {uint8_t(w/3),uint8_t(h/3)};
        WS2812FX effect;
        effect.init(active_count, pixels, false);
        effect.setSpatialSource(acquire);
        effect.setSpeed(255);
        for (unsigned m = 0; m < 6; ++m) {
            effect.setMode(0, FX_MODE_SPATIAL_VERTICAL + m);
            const auto kind = static_cast<Effect>(m);
            origin = static_cast<SpatialSource>(m % 3);
            for (unsigned p = 0; p <= 256; ++p) {
                tick += 23;
                const unsigned before = reads;
                assert(spatial_service(effect) && reads == before + 1);
                for (unsigned i = 0; i < 7; ++i) {
                    const auto point = coords[i];
                    const spatial_fx::Frame frame(kind, uint8_t(p), width, height);
                    const auto expected = reference_index(kind, w, h, point.x, point.y, p % 256);
                    assert(spatial_fx::index(frame, point.x, point.y) == expected);
                    check_pixel(i, reference_wheel(expected));
                    if (kind == Effect::Noise && p == 255)
                        assert(std::abs(int(expected) - int(spatial_fx::index(
                            {kind, 0, width, height}, point.x, point.y))) <= 4);
                }
                check_pixel(7, 0);
            }
        }
    }

    width = 4; height = 2;
    for (auto &point : coords) point = {3,1};
    WS2812FX effect;
    effect.init(active_count, pixels, false);
    effect.setSpatialSource(acquire);
    effect.setSegment(0, 1, 6);
    effect.setMode(0, FX_MODE_SPATIAL_VERTICAL);
    pixels[0] = pixels[6] = CRGB(9,17,29);
    for (unsigned i = 0; i < 5; ++i) {
        effect.setSpeed(speeds[i]);
        tick += 1000;
        assert(spatial_service(effect));
        check_pixel(1, reference_wheel(uint8_t(192 - 2 * i)));
        const auto before = frames;
        tick += delays[i] - 1;
        assert(spatial_service(effect) && frames == before);
        ++tick;
        assert(spatial_service(effect) && frames == before + 1);
        check_pixel(1, reference_wheel(uint8_t(191 - 2 * i)));
    }
    check_pixel(0, 0x09111d);
    check_pixel(6, 0x09111d);
    effect.show();  // Re-submit RGB without evaluating an effect.
    const auto before = frames;
    unavailable = true;
    tick += 1000;
    assert(!spatial_service(effect) && frames == before);
    check_pixel(1, reference_wheel(183));
    unavailable = false;
    coords[1] = {0,0};
    tick += 1000;
    assert(spatial_service(effect) && frames == before + 1);
    check_pixel(1, reference_wheel(246)); // New geometry, continuing P=10.
    effect.setMode(0, FX_MODE_SPATIAL_HORIZONTAL);
    tick += 1000;
    assert(spatial_service(effect));
    check_pixel(1, reference_wheel(0));
    effect.setMode(0, FX_MODE_STATIC);
    const auto acquisitions = reads;
    tick += 1000;
    assert(effect.service() && reads == acquisitions);
#if MAX_NUM_SEGMENTS > 1
    WS2812FX two;
    two.init(active_count, pixels, false);
    two.setSpatialSource(acquire);
    two.setSegment(0, 0, 4);
    two.setSegment(1, 4, 8);
    two.setMode(0, FX_MODE_SPATIAL_VERTICAL);
    two.setMode(1, FX_MODE_SPATIAL_HORIZONTAL);
    two.setSpeed(0, 255);
    two.setSpeed(1, 255);
    const auto reads_before = reads;
    tick += 1000;
    assert(spatial_service(two) && reads == reads_before + 1);
    check_pixel(0, reference_wheel(192));
    check_pixel(4, reference_wheel(192));
    check_pixel(7, 0);
#endif
    for (bool english : {false,true}) {
        const char *names = ws2812fx_get_modes_json(english, nullptr);
        unsigned separators = 0;
        for (const char *p = names; *p && *p != ']'; ++p) separators += *p == ',';
        assert(separators == MODE_COUNT - 1);
        assert(std::strstr(names, english ? "2D Noise" : "2D Пространственный шум"));
        assert(std::strstr(names, english ? "2D Vertical Line" : "2D Вертикальная линия"));
        assert(std::strstr(names, english ? "2D Horizontal Line" : "2D Горизонтальная линия"));
    }
    std::fprintf(stderr, "PASS six effects, 256 phases, registry RU/EN, speed, ranges and failed snapshots\n");
}

static bool unexpected_snapshot(uint16_t, SpatialFrame &)
{
    assert(false && "ordinary effects must not read the spatial map");
    return false;
}

static void check_line_effects()
{
    const unsigned speeds[] = {0, 64, 128, 192, 255};
    const unsigned delays[] = {748, 83, 44, 30, 23};
    const uint32_t sentinel = 0x09111d;
    const uint32_t unlit = 0;
    active_count = 8;
    const Coord scatter[] = {{3,0},{0,1},{2,0},{1,1},{0,0},{2,1},{2,0},{1,0}};
    WS2812FX effect;
    effect.init(active_count, pixels, false);
    effect.setSpatialSource(acquire);
    effect.setSpeed(255);
    effect.setColor(0, 0x123456);
    // SEGCOLOR(0) passes gamma32, matching every other effect's primary color.
    const uint32_t lit = (uint32_t(effect.gamma8(0x12)) << 16) |
                         (uint32_t(effect.gamma8(0x34)) << 8) | effect.gamma8(0x56);

    // 4x2 matrix, vertical: sweep x 0..3 in physical order with duplicates, wrap to 0.
    for (unsigned i = 0; i < active_count; ++i) coords[i] = scatter[i];
    width = 4; height = 2;
    effect.setMode(0, FX_MODE_SPATIAL_LINE_VERTICAL);
    for (unsigned frame = 0; frame < 4; ++frame) {
        tick += 1000;
        assert(spatial_service(effect));
        for (unsigned i = 0; i < 7; ++i)
            check_pixel(i, coords[i].x == frame ? lit : unlit);
        check_pixel(7, unlit); // The unassigned LED stays black.
        assert(effect.getSegmentRuntime().step == (frame + 1) % 4);
    }
    tick += 1000;
    assert(spatial_service(effect));
    for (unsigned i = 0; i < 7; ++i)
        check_pixel(i, coords[i].x == 0 ? lit : unlit);
    assert(effect.getSegmentRuntime().step == 1);

    // 16x8 matrix, horizontal: sweep y 0..15 over sparse coordinates.
    const Coord wide[] = {{15,7},{0,4},{8,2},{3,1},{12,5},{8,2},{1,6},{15,0}};
    for (unsigned i = 0; i < active_count; ++i) coords[i] = wide[i];
    width = 16; height = 8;
    effect.setMode(0, FX_MODE_SPATIAL_LINE_HORIZONTAL);
    for (unsigned frame = 0; frame < 8; ++frame) {
        tick += 1000;
        assert(spatial_service(effect));
        for (unsigned i = 0; i < 7; ++i)
            check_pixel(i, coords[i].y == frame ? lit : unlit);
        check_pixel(7, unlit);
    }
    assert(effect.getSegmentRuntime().step == 0); // Wrapped after y=7.
    tick += 1000;
    assert(spatial_service(effect));
    check_pixel(3, unlit); // y=0 on the next sweep; y=1 comes after.
    assert(effect.getSegmentRuntime().step == 1);

    // Speed control: one cell per scheduled frame at each control interval.
    for (unsigned i = 0; i < active_count; ++i) coords[i] = scatter[i];
    width = 4; height = 2;
    effect.setMode(0, FX_MODE_SPATIAL_LINE_VERTICAL);
    tick += 1000;
    assert(spatial_service(effect));
    for (unsigned i = 0; i < 5; ++i) {
        effect.setSpeed(speeds[i]);
        tick += 1000;
        assert(spatial_service(effect));
        const auto shown = frames;
        tick += delays[i] - 1;
        assert(spatial_service(effect) && frames == shown);
        tick += 1;
        assert(spatial_service(effect) && frames == shown + 1);
    }

    // 1x1 area: the line is stationary.
    width = 1; height = 1;
    for (unsigned i = 0; i < active_count; ++i) coords[i] = {0,0};
    for (auto mode : {FX_MODE_SPATIAL_LINE_VERTICAL, FX_MODE_SPATIAL_LINE_HORIZONTAL}) {
        effect.setMode(0, mode);
        for (unsigned frame = 0; frame < 3; ++frame) {
            tick += 1000;
            assert(spatial_service(effect));
            for (unsigned i = 0; i < 7; ++i) check_pixel(i, lit);
            check_pixel(7, unlit);
            assert(effect.getSegmentRuntime().step == 0);
        }
    }

    // One-dimensional maps: the single column or row is stationary as well.
    const Coord column[] = {{0,0},{0,2},{0,1},{0,3},{0,0},{0,2},{0,3},{0,1}};
    width = 1; height = 4;
    for (unsigned i = 0; i < active_count; ++i) coords[i] = column[i];
    effect.setMode(0, FX_MODE_SPATIAL_LINE_VERTICAL);
    for (unsigned frame = 0; frame < 3; ++frame) {
        tick += 1000;
        assert(spatial_service(effect));
        for (unsigned i = 0; i < 7; ++i) check_pixel(i, lit);
        assert(effect.getSegmentRuntime().step == 0);
    }
    const Coord row[] = {{3,0},{0,0},{2,0},{1,0},{0,0},{2,0},{2,0},{1,0}};
    width = 4; height = 1;
    for (unsigned i = 0; i < active_count; ++i) coords[i] = row[i];
    effect.setMode(0, FX_MODE_SPATIAL_LINE_HORIZONTAL);
    for (unsigned frame = 0; frame < 3; ++frame) {
        tick += 1000;
        assert(spatial_service(effect));
        for (unsigned i = 0; i < 7; ++i) check_pixel(i, lit);
        assert(effect.getSegmentRuntime().step == 0);
    }

    // An empty column: position x=1 lights nothing but still advances.
    const Coord gap[] = {{0,0},{2,0},{3,1},{0,1},{2,1},{3,0},{2,0},{0,0}};
    for (unsigned i = 0; i < active_count; ++i) coords[i] = gap[i];
    width = 4; height = 2;
    effect.setMode(0, FX_MODE_SPATIAL_LINE_VERTICAL);
    for (unsigned frame = 0; frame < 4; ++frame) {
        tick += 1000;
        assert(spatial_service(effect));
        for (unsigned i = 0; i < 7; ++i)
            check_pixel(i, coords[i].x == frame ? lit : unlit);
    }

    // A 256x256 map: sweep deep into the axis, then shrink mid-animation.
    width = 256; height = 256;
    origin = SpatialSource::Virtual;
    for (unsigned i = 0; i < active_count; ++i) coords[i] = {uint8_t(i), 0};
    effect.setMode(0, FX_MODE_SPATIAL_LINE_VERTICAL);
    for (unsigned frame = 0; frame <= 200; ++frame) {
        tick += 1000;
        assert(spatial_service(effect));
    }
    assert(effect.getSegmentRuntime().step == 201);
    width = 2; // Normalize into the new extent, then wrap.
    tick += 1000;
    assert(spatial_service(effect));
    for (unsigned i = 0; i < 7; ++i)
        check_pixel(i, coords[i].x == 1 ? lit : unlit);
    assert(effect.getSegmentRuntime().step == 0);
    tick += 1000;
    assert(spatial_service(effect));
    for (unsigned i = 0; i < 7; ++i)
        check_pixel(i, coords[i].x == 0 ? lit : unlit);
    assert(effect.getSegmentRuntime().step == 1);
    origin = SpatialSource::Auto;

    // An unavailable snapshot skips the frame without advancing the position.
    for (unsigned i = 0; i < active_count; ++i) coords[i] = scatter[i];
    width = 4; height = 2;
    effect.setMode(0, FX_MODE_SPATIAL_LINE_VERTICAL);
    tick += 1000;
    assert(spatial_service(effect));
    const auto held = effect.getSegmentRuntime().step;
    const auto shown = frames;
    unavailable = true;
    tick += 1000;
    assert(!spatial_service(effect) && frames == shown);
    assert(effect.getSegmentRuntime().step == held);
    unavailable = false;
    tick += 1000;
    assert(spatial_service(effect) && frames == shown + 1);
    assert(effect.getSegmentRuntime().step == held + 1);
    for (unsigned i = 0; i < 7; ++i)
        check_pixel(i, coords[i].x == held ? lit : unlit);

    // Segment boundaries: only the [1,6) range is rewritten each frame.
    effect.setSegment(0, 1, 6);
    pixels[0] = pixels[6] = CRGB(9,17,29);
    const auto bounded = effect.getSegmentRuntime().step; // setSegment resets to 0.
    tick += 1000;
    assert(spatial_service(effect));
    for (unsigned i = 1; i < 6; ++i)
        check_pixel(i, coords[i].x == bounded ? lit : unlit);
    check_pixel(0, sentinel);
    check_pixel(6, sentinel);
    effect.setSegment(0, 0, 8);

    // WEB/API registry: new modes expose localized names.
    for (bool english : {false, true}) {
        const char *names = ws2812fx_get_modes_json(english, nullptr);
        assert(std::strstr(names, english ? "2D Vertical Line" : "2D Вертикальная линия"));
        assert(std::strstr(names, english ? "2D Horizontal Line" : "2D Горизонтальная линия"));
    }
    std::fprintf(stderr, "PASS line effects: matrices, 1D, 1x1, 256x256, gaps, wrap, resize, failed snapshots\n");
}
static void check_extended_effects()
{
    const uint16_t sizes[][2] = {{256, 256}, {24, 11}, {1, 256}, {256, 1}, {1, 1}};
    uint32_t signatures[16] = {};
    active_count = 8;
    unavailable = false;
    origin = SpatialSource::User;

    for (int mode = 113; mode < MODE_COUNT; ++mode) {
        assert(WS2812FX::isSpatialMode(mode));
        WS2812FX effect;
        effect.init(active_count, pixels, false);
        effect.setSpatialSource(acquire);
        effect.setSpeed(255);
        effect.setColor(0, 0xff0000);
        effect.setMode(0, mode);

        for (const auto &size : sizes) {
            width = size[0]; height = size[1];
            const auto right = uint8_t(width - 1), bottom = uint8_t(height - 1);
            coords[0] = {0, 0};
            coords[1] = {right, bottom};
            coords[2] = {uint8_t(right / 2), uint8_t(bottom / 2)};
            coords[3] = {0, bottom};
            coords[4] = {right, 0};
            coords[5] = {uint8_t(right / 4), uint8_t(bottom / 3)};
            coords[6] = coords[2];
            if (mode < 121 && width != 256) break;
            const uint8_t speed = width == 1 ? 0 : 255;
            effect.setSpeed(speed);
            effect.setMode(0, FX_MODE_STATIC);
            effect.setMode(0, mode);
            uint32_t first = 0;
            bool changes = false;
            checksum = 0;
            for (unsigned phase = 0; phase <= 256; ++phase) {
                effect.setBrightness(phase & 1 ? 0 : 255);
                tick += 1000;
                assert(spatial_service(effect));
                assert(effect.getSegmentRuntime().next_time - tick == (speed ? 23U : 748U));
                assert(brightness == (phase & 1 ? 0 : 255));
                const CRGB center = pixels[2];
                check_pixel(6, (uint32_t(center.r) << 16) | (uint32_t(center.g) << 8) | center.b);
                check_pixel(7, 0);

                uint32_t frame = 0;
                for (unsigned i = 0; i < 7; ++i)
                    for (auto channel : {pixels[i].r, pixels[i].g, pixels[i].b})
                        frame = (frame ^ channel) * 16777619U;
                if (!phase) first = frame;
                changes |= frame != first;
                if (phase == 256 && mode >= 121) assert(frame == first);
                if (mode == FX_MODE_SPATIAL_SCANNER && width == 256 && height == 256) {
                    if (phase == 0) { check_pixel(0, 0xff0000); check_pixel(1, 0); }
                    if (phase == 128) { check_pixel(0, 0); check_pixel(1, 0xff0000); }
                    if (phase == 129) assert(pixels[1].r >= 250);
                }
                if (mode == FX_MODE_SPATIAL_FIRE && height > 1) {
                    check_pixel(0, 0);
                    assert(pixels[1].r > 0);
                }
            }
            if (width == 256 && height == 256) {
                assert(changes);
                const unsigned slot = mode - 113;
                for (unsigned i = 0; i < slot; ++i) assert(signatures[i] != checksum);
                signatures[slot] = checksum;
            }
        }

        if (mode >= 121) {
            unavailable = true;
            const auto step = effect.getSegmentRuntime().step;
            const auto before = frames;
            tick += 1000;
            assert(!spatial_service(effect) && effect.getSegmentRuntime().step == step && frames == before);
            unavailable = false;
        }
    }
    assert(!WS2812FX::isSpatialMode(129));
    std::fprintf(stderr, "PASS eight new 2D effects: distinct frames, sparse/resized maps, reflection, phase wrap and no frame allocations\n");
}
#endif

int main()
{
    for (const uint16_t count : {1, 17, 128}) {
        for (uint8_t mode = 0; mode < 113; ++mode) {
            WS2812FX effect;
            active_count = count;
            for (auto &pixel : pixels) pixel = CRGB(9, 17, 29);
            tick = 0;
            frames = 0;
            checksum = 2166136261U;
            effect.init(count, pixels, false);
#ifndef TEST_FX_BASELINE
            effect.setSpatialSource(unexpected_snapshot);
#endif
            effect.setMode(0, mode);
            effect.setRandomSeed(31337);
            effect.setBrightness(160);
            effect.trigger();
            for (tick = 1; tick <= 1500; tick += 20) effect.service();
            assert(frames);
            for (unsigned i = count; i < sizeof(pixels) / sizeof(pixels[0]); ++i)
                assert(pixels[i].r == 9 && pixels[i].g == 17 && pixels[i].b == 29);
            std::printf("%u %u %u %08x\n", count, mode, frames, checksum);
        }
    }
    WS2812FX effect;
    active_count = 128;
    effect.init(active_count, pixels, false);
    for (auto &pixel : pixels) pixel = CRGB(255,255,255);
    effect.setBrightness(255);
    effect.ablMilliampsMax = 350;
    effect.show();
    assert(brightness < 255 && brightness > 0);
    effect.ablMilliampsMax = 0;
    effect.show();
    assert(brightness == 255);
#ifndef TEST_FX_BASELINE
    check_spatial_effects();
    check_line_effects();
    check_extended_effects();
#endif
}
