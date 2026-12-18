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
static uint32_t show_delay;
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
    tick += show_delay;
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

#ifndef TEST_FX_BASELINE
static void check_dynamic_output()
{
    for (uint8_t mode : {FX_MODE_STATIC, FX_MODE_FLASH_SPARKLE, FX_MODE_SPATIAL_VERTICAL}) {
        uint32_t expected_calls[91] = {}, expected_steps[91] = {};
        for (unsigned scenario = 0; scenario < 3; ++scenario) {
            WS2812FX effect;
            tick = frames = 0;
            active_count = 8;
            width = height = 8;
            effect.init(active_count, pixels, false);
            effect.setSpatialSource(acquire);
            effect.setMode(0, mode);
            effect.setRandomSeed(31337);
            effect.setBrightness(160);
            effect.setSpeed(0);
            for (unsigned sample = 0; sample <= 90; ++sample) {
                tick = sample * 10;
                if (sample % 3 == 1) {
                    if (scenario == 1) effect.setDynamicBrightness(sample & 1 ? 80 : 160);
                    if (scenario == 2) effect.setDynamicColor(0, sample & 1 ? 0x80 : 0x800000);
                }
                assert(effect.service());
                const auto &runtime = effect.getSegmentRuntime();
                if (!scenario) {
                    expected_calls[sample] = runtime.call;
                    expected_steps[sample] = runtime.step;
                } else {
                    assert(runtime.call == expected_calls[sample]);
                    assert(runtime.step == expected_steps[sample]);
                }
                if (mode == FX_MODE_STATIC && scenario == 2 && sample == 2)
                    check_pixel(0, effect.gamma8(0x80));
            }
            if (scenario == 1 || (scenario == 2 && mode == FX_MODE_STATIC))
                assert(frames > expected_calls[90]);
            if (scenario == 2 && mode != FX_MODE_STATIC)
                assert(frames == expected_calls[90]);
        }
    }

    WS2812FX effect;
    tick = frames = 0;
    active_count = 8;
    effect.init(active_count, pixels, false);
    effect.setColor(0, 0xffffff);
    effect.gammaCorrectBri = true;
    effect.setBrightness(100);
    assert(effect.service());
    tick = 30;
    effect.setDynamicBrightness(160);
    assert(effect.service() && brightness == effect.gamma8(160));
    tick = 60;
    effect.ablMilliampsMax = 110;
    effect.setDynamicBrightness(255);
    assert(effect.service() && brightness < effect.gamma8(255));
    assert(frames == 3 && effect.getSegmentRuntime().call == 1);

    WS2812FX busy;
    tick = frames = 0;
    busy.init(active_count, pixels, false);
    busy.setSpatialSource(acquire);
    busy.setMode(0, FX_MODE_SPATIAL_VERTICAL);
    busy.setSpeed(0);
    assert(busy.service());
    tick = 400;
    show_delay = 25;
    busy.setDynamicBrightness(100);
    assert(busy.service() && tick == 425 && frames == 2);
    show_delay = 0;
    busy.setDynamicSpeed(0, 255);
    const auto &runtime = busy.getSegmentRuntime();
    assert(runtime.next_time == 435);
    tick = runtime.next_time;
    assert(busy.service() && runtime.step == 2 && frames == 2);
    tick = 440;
    assert(busy.service() && runtime.step == 2 && frames == 3);
}

static void check_dynamic_deadline()
{
    for (uint32_t start : {0U, UINT32_MAX - 100U}) {
        WS2812FX effect;
        tick = start;
        active_count = 8;
        width = height = 8;
        effect.init(active_count, pixels, false);
        effect.setSpatialSource(acquire);
        effect.setMode(0, FX_MODE_SPATIAL_VERTICAL);
        effect.setSpeed(0);
        assert(effect.service());
        const auto &runtime = effect.getSegmentRuntime();
        assert(runtime.next_time == start + 748 && runtime.step == 1);
        tick = start + 187;
        effect.setDynamicSpeed(0, 255);
        assert(runtime.next_time == start + 205 && runtime.step == 1);
        tick = start + 197;
        effect.setDynamicSpeed(0, 0);
        assert(runtime.next_time == start + 433 && runtime.step == 1);
        for (; tick != start + 433; ++tick) {
            assert(effect.service());
            assert(runtime.step == 1);
        }
        effect.setDynamicSpeed(0, 255);
        assert(runtime.next_time == tick && effect.service() && runtime.step == 2);
        for (unsigned offset = 1; offset <= 800; ++offset) {
            tick = start + 433 + offset;
            const auto prior = runtime.step;
            effect.setDynamicSpeed(0, offset & 1 ? 255 : 96);
            assert(runtime.step == prior);
            assert(effect.service());
            assert(runtime.step == prior || runtime.step == prior + 1U);
        }
        assert(runtime.step > 2 && runtime.step < 40);
    }

    for (uint8_t mode : {FX_MODE_FLASH_SPARKLE, FX_MODE_HYPER_SPARKLE}) {
        WS2812FX effect;
        active_count = 8;
        tick = 0;
        effect.init(active_count, pixels, false);
        effect.setMode(0, mode);
        effect.setRandomSeed(31337);
        effect.setSpeed(0);
        assert(effect.service());
        const auto &runtime = effect.getSegmentRuntime();
        bool saw_pause = false, saw_flash = false;
        for (unsigned sample = 1; sample <= 100; ++sample) {
            const uint32_t deadline = runtime.next_time;
            tick += 10;
            if (deadline - tick <= 265U) {
                const unsigned speed = effect.getSpeed();
                effect.setDynamicSpeed(0, speed ? 0 : 64);
                if (runtime.speedTiming == WS2812FX::segment_runtime::SpeedTiming::Fixed) {
                    assert(runtime.next_time == deadline);
                    saw_flash = true;
                } else if (deadline != tick) {
                    assert(speed ? runtime.next_time > deadline : runtime.next_time < deadline);
                    saw_pause = true;
                }
            }
            assert(effect.service());
        }
        assert(saw_pause && saw_flash);
    }

    WS2812FX lightning;
    active_count = 8;
    tick = 0;
    lightning.init(active_count, pixels, false);
    lightning.setMode(0, FX_MODE_LIGHTNING);
    lightning.setRandomSeed(31337);
    lightning.setSpeed(0);
    const auto &runtime = lightning.getSegmentRuntime();
    bool retimed_pause = false;
    for (unsigned index = 0; index < 100; ++index) {
        assert(lightning.service());
        if (runtime.speedTiming == WS2812FX::segment_runtime::SpeedTiming::LightningPause &&
            runtime.intervalMs > 30) {
            const auto deadline = runtime.next_time;
            const auto rng = runtime.rng;
            ++tick;
            lightning.setDynamicSpeed(0, 255);
            assert(runtime.next_time < deadline && runtime.intervalMs == MIN_SHOW_DELAY);
            assert(runtime.rng == rng);
            retimed_pause = true;
            break;
        }
        tick = runtime.next_time;
    }
    assert(retimed_pause);
}

static void check_dynamic_phase()
{
    for (uint8_t mode : {FX_MODE_RAINBOW, FX_MODE_BREATH}) {
        WS2812FX effect;
        active_count = 8;
        tick = UINT32_MAX - 120;
        effect.init(active_count, pixels, false);
        effect.setMode(0, mode);
        effect.setSpeed(64);
        effect.timebase = 20;
        const auto &runtime = effect.getSegmentRuntime();
        const auto rate = [mode](uint8_t speed) {
            return mode == FX_MODE_RAINBOW ? (speed >> 2) + 2 : (speed >> 3) + 10;
        };
        assert(effect.service() && runtime.phaseOffset == 0);
        uint16_t phase = (tick + effect.timebase) * rate(64);
        for (uint8_t speed : {uint8_t(0), uint8_t(255), uint8_t(32), uint8_t(0), uint8_t(64)}) {
            tick += 30;
            phase += 30 * rate(effect.getSpeed());
            const uint32_t call = runtime.call;
            effect.setDynamicSpeed(0, speed);
            assert(uint16_t((tick + effect.timebase) * rate(speed) + runtime.phaseOffset) == phase);
            assert(runtime.call == call && effect.service() && runtime.call == call + 1);
        }
        effect.setMode(0, FX_MODE_STATIC);
        assert(runtime.phaseOffset == 0);
    }
}

static void audio_2d_replay(const char *path)
{
    struct Sample { unsigned tick, speed, brightness, r, g, b; };
    Sample input[1024];
    FILE *file = fopen(path, "r"); assert(file);
    char line[256]; assert(fgets(line, sizeof(line), file));
    unsigned count=0;
    while (fgets(line,sizeof(line),file)) {
        assert(count<1024); auto &s=input[count++];
        assert(sscanf(line,"%u,%u,%u,%u,%u,%u",&s.tick,&s.speed,&s.brightness,&s.r,&s.g,&s.b)==6);
    }
    fclose(file); assert(count>1);
    const unsigned start=input[0].tick;
    for (unsigned i=0;i<count;++i) input[i].tick-=start;
    puts("mode,tick,event,sample,speed,brightness,rgb,call,phase,hal_b,r,g,b,hash,rgb_match,rgb_delta,base_energy");
    for (unsigned mode=113;mode<=128;++mode) {
        WS2812FX effect;
        active_count=8; width=4; height=2; unavailable=false; origin=SpatialSource::User;
        tick=frames=show_delay=0;
        for (unsigned i=0;i<active_count;++i) { coords[i]={uint8_t(i%4),uint8_t(i/4)}; pixels[i]=CRGB::Black; }
        const unsigned extent=mode==119?width:mode==120?height:256;
        CRGB reference[256][8];
        {
            WS2812FX base;
            base.init(active_count,pixels,false); base.setSpatialSource(acquire); base.setMode(0,mode);
            base.setSpeed(255); base.setColor(0,0xffffff); base.setBrightness(255); base.ablMilliampsMax=0;
            for (unsigned phase=0;phase<extent;++phase) {
                tick=phase*30; assert(spatial_service(base));
                memcpy(reference[phase],pixels,sizeof(reference[phase]));
            }
        }
        tick=frames=0;
        for (unsigned i=0;i<active_count;++i) pixels[i]=CRGB::Black;
        effect.init(active_count,pixels,false); effect.setSpatialSource(acquire); effect.setMode(0,mode);
        effect.setRandomSeed(31337); effect.ablMilliampsMax=0;
        unsigned index=0; uint32_t rgb=0;
        const auto emit=[&](const char *event) {
            const auto &rt=effect.getSegmentRuntime();
            unsigned r=0,g=0,b=0; uint32_t hash=2166136261U;
            for (unsigned i=0;i<active_count;++i) {
                r+=(pixels[i].r*brightness+127U)/255U; g+=(pixels[i].g*brightness+127U)/255U; b+=(pixels[i].b*brightness+127U)/255U;
                for (uint8_t channel : {pixels[i].r,pixels[i].g,pixels[i].b}) hash=(hash^channel)*16777619U;
            }
#ifdef AUDIO_2D_OLD
            const unsigned phase=(rt.step+extent-1)%extent;
#else
            const unsigned phase=rt.spatialDisplayed;
#endif
            bool match=true; unsigned delta=0, energy=0;
            const bool primary=mode==119 || mode==120 || mode==128;
            const CRGB target(effect.gamma32(rgb));
            for (unsigned i=0;i<active_count;++i) {
                const CRGB &base=reference[phase][i];
                const unsigned m=MAX(base.r,MAX(base.g,base.b));
                energy+=m;
                const auto expected=[&](uint8_t channel, uint8_t external) {
                    if (primary) return mode==128 ? (external*MIN(m+1U,256U))>>8 : (m*external+127U)/255U;
                    return (channel+(m*external+127U)/255U+1U)/2U;
                };
                match &= pixels[i].r==expected(base.r,target.r) && pixels[i].g==expected(base.g,target.g) && pixels[i].b==expected(base.b,target.b);
                delta+=abs(int(pixels[i].r)-base.r)+abs(int(pixels[i].g)-base.g)+abs(int(pixels[i].b)-base.b);
            }
            printf("%u,%u,%s,%u,%u,%u,%06x,%u,%u,%u,%u,%u,%u,%08x,%u,%u,%u\n",mode,tick,event,index,input[index].speed,input[index].brightness,rgb,unsigned(rt.call),phase,brightness,r,g,b,hash,unsigned(match && energy),delta,energy);
        };
        for (tick=0;tick<=input[count-1].tick+40;tick+=10) {
            if (tick==0 || (index+1<count && tick>=input[index+1].tick)) {
                if (tick) ++index;
                const auto &s=input[index]; rgb=(s.r<<16)|(s.g<<8)|s.b;
                effect.setDynamicSpeed(0,s.speed); effect.setDynamicBrightness(s.brightness); effect.setDynamicColor(0,rgb);
#ifndef AUDIO_2D_OLD
                effect.setSpatialExternal(0,true,true);
#endif
                emit("command");
            }
            const unsigned before=frames, call=effect.getSegmentRuntime().call;
            assert(spatial_service(effect));
            if (frames!=before) emit(effect.getSegmentRuntime().call!=call?"step":"show");
        }
    }
}
#ifndef AUDIO_2D_OLD
static void check_audio_2d_external()
{
    for (unsigned mode=113;mode<=128;++mode) {
        for (unsigned mask=1;mask<=7;++mask) {
            WS2812FX effect;
            tick=frames=show_delay=0; active_count=8; width=4; height=2; unavailable=false; origin=SpatialSource::User;
            for (unsigned i=0;i<active_count;++i) { coords[i]={uint8_t(i%4),uint8_t(i/4)}; pixels[i]=CRGB::Black; }
            effect.init(active_count,pixels,false); effect.setSpatialSource(acquire); effect.setMode(0,mode);
            effect.setSpeed(0); effect.setColor(0,0xff0000); effect.setBrightness(255); effect.ablMilliampsMax=0;
            assert(spatial_service(effect));
            auto &rt=effect.getSegmentRuntime();
            const unsigned initial=rt.spatialDisplayed, rng=rt.rng;
            effect.setSpatialExternal(0,mask&1,mask&4);
            assert(rt.externalSpeed==bool(mask&1) && rt.externalRgb==bool(mask&4));
            if (mask&2) effect.setDynamicBrightness(128);
            if (mask&4) effect.setDynamicColor(0,0x00ff00);
            tick=20; assert(spatial_service(effect));
            if (!(mask&1)) { assert(rt.spatialDisplayed==initial); assert(rt.call==1); }
            assert(rt.rng==rng);
            effect.setSpatialExternal(0,false,false);
            assert(!rt.externalRgb && !rt.externalSpeed);
            tick=40; assert(spatial_service(effect)); assert(rt.rng==rng);
        }
        WS2812FX effect;
        tick=frames=show_delay=0; active_count=8; width=4; height=2;
        effect.init(active_count,pixels,false); effect.setSpatialSource(acquire); effect.setMode(0,mode);
        effect.setSpeed(0); effect.setColor(0,0xff0000); effect.setBrightness(255); effect.ablMilliampsMax=0;
        assert(spatial_service(effect));
        CRGB original[8], red[8], green[8]; memcpy(original,pixels,sizeof(original));
        auto &rt=effect.getSegmentRuntime();
        const uint32_t call=rt.call, step=rt.step, next=rt.next_time, anchor=rt.intervalAnchor, rng=rt.rng;
        effect.setSpatialExternal(0,false,true);
        tick=20; assert(spatial_service(effect)); memcpy(red,pixels,sizeof(red));
        effect.setDynamicColor(0,0x00ff00);
        tick=40; assert(spatial_service(effect)); memcpy(green,pixels,sizeof(green));
        effect.setDynamicColor(0,0xff0000);
        tick=60; assert(spatial_service(effect)); assert(!memcmp(red,pixels,sizeof(red)));
        uint32_t diff=0, maximum=0;
        for (unsigned i=0;i<active_count;++i) {
            diff+=abs(int(red[i].r)-green[i].r)+abs(int(red[i].g)-green[i].g)+abs(int(red[i].b)-green[i].b);
            maximum+=MAX(original[i].r,MAX(original[i].g,original[i].b));
        }
        if (maximum) assert(diff*100 >= maximum*2*(mode==119||mode==120||mode==128?95:45));
        effect.setSpatialExternal(0,false,false);
        tick=80; assert(spatial_service(effect)); assert(!memcmp(original,pixels,sizeof(original)));
        assert(rt.call==call && rt.step==step && rt.next_time==next && rt.intervalAnchor==anchor && rt.rng==rng);
    }
    // Compare integral phase at every scheduled render across timer wrap.
    for (unsigned mode=113;mode<=128;++mode) {
        for (unsigned rate : {10U,25U,50U}) {
            for (unsigned twiceFrequency : {1U,2U,4U,8U}) {
                WS2812FX effect;
                const uint32_t start=0xffffff00U;
                tick=start; frames=show_delay=0; active_count=8; width=4; height=2; unavailable=false;
                effect.init(active_count,pixels,false); effect.setSpatialSource(acquire); effect.setMode(0,mode);
                effect.setSpeed(64); effect.setBrightness(255); effect.ablMilliampsMax=0;
                effect.setSpatialExternal(0,true,false);
                const unsigned extent=mode==119?width:mode==120?height:256;
                const double vmax=extent==256?128:MIN(2U*extent,24U), vmin=extent==256?4:vmax/8;
                unsigned speed=64; double integral=0;
                unsigned lastFrame=0;
                for (unsigned elapsed=0;elapsed<=4000;elapsed+=10) {
                    tick=start+elapsed;
                    if (elapsed) integral+=0.01*(vmin+(vmax-vmin)*speed/255.0);
                    if (elapsed && elapsed%(1000/rate)==0) {
                        speed=(elapsed*twiceFrequency/1000)%2?192:64;
                        effect.setDynamicSpeed(0,speed);
                    }
                    const unsigned before=frames, call=effect.getSegmentRuntime().call;
                    assert(spatial_service(effect));
                    const auto &rt=effect.getSegmentRuntime();
                    if (rt.call!=call) {
                        double actual=rt.spatialPhase/65536.0;
                        double expected=fmod(integral,extent);
                        const double error=fabs(actual-expected);
                        assert(MIN(error,extent-error)<=1.0);
                    }
                    if (frames!=before) {
                        if (before) assert(elapsed-lastFrame>=MIN_SHOW_DELAY);
                        lastFrame=elapsed;
                    }
                }
                effect.setSpatialExternal(0,false,false);
                assert(!effect.getSegmentRuntime().externalSpeed);
            }
        }
        // Map outage freezes the accumulator until the next successful snapshot.
        {
            WS2812FX effect;
            tick=frames=show_delay=0; active_count=8; width=4; height=2; unavailable=false;
            effect.init(active_count,pixels,false); effect.setSpatialSource(acquire); effect.setMode(0,mode);
            effect.setSpeed(255); effect.setSpatialExternal(0,true,false);
            assert(spatial_service(effect)); tick=30; assert(spatial_service(effect));
            unavailable=true; tick=60; assert(!spatial_service(effect));
            const uint32_t paused=effect.getSegmentRuntime().spatialPhase;
            tick=500; assert(!spatial_service(effect));
            assert(effect.getSegmentRuntime().spatialPhase==paused);
            unavailable=false; tick=530; assert(spatial_service(effect));
            assert(effect.getSegmentRuntime().spatialPhase==paused);
            width=height=1; for (unsigned i=0;i<active_count;++i) coords[i]={0,0};
            tick=560; assert(spatial_service(effect));
            if (mode==119 || mode==120) assert(effect.getSegmentRuntime().spatialDisplayed==0);
            width=4; height=2; for (unsigned i=0;i<active_count;++i) coords[i]={uint8_t(i%4),uint8_t(i/4)};
        }
        // Low-speed RGB-only impulses at different offsets, including near a normal step.
        for (unsigned offset : {30U,100U,710U,740U}) {
            for (unsigned duration : {50U,100U,200U,500U}) {
                WS2812FX effect;
                tick=frames=show_delay=0; active_count=8; width=4; height=2; unavailable=false;
                effect.init(active_count,pixels,false); effect.setSpatialSource(acquire); effect.setMode(0,mode);
                effect.setSpeed(0); effect.setColor(0,0xff0000); effect.setBrightness(255); effect.ablMilliampsMax=0;
                effect.setSpatialExternal(0,false,true);
                unsigned onset=UINT32_MAX, returnTime=UINT32_MAX;
                for (tick=0;tick<=offset+duration+60;tick+=10) {
                    if (tick==offset) effect.setDynamicColor(0,0x00ff00);
                    if (tick==offset+duration) effect.setDynamicColor(0,0xff0000);
                    const unsigned before=frames;
                    assert(spatial_service(effect));
                    if (frames!=before && !effect.getSegmentRuntime().spatialDirty) {
                        if (tick>=offset && tick<offset+duration && onset==UINT32_MAX) onset=tick;
                        if (tick>=offset+duration && returnTime==UINT32_MAX) returnTime=tick;
                    }
                }
                assert(onset>=offset && onset-offset<=40);
                assert(returnTime>=offset+duration && returnTime-offset-duration<=40);
            }
        }
    }
    fprintf(stderr,"PASS all 16 phase integrators across wrap, 0.5�4 Hz at 10/25/50 Hz and RGB pulse latency <=40 ms\n");

    fprintf(stderr,"PASS all 16 spatial effects, seven masks, RGB repaint, palette restoration\n");
}
#endif

static void audio_2d_trace()
{
    const uint8_t modes[] = {FX_MODE_STATIC, FX_MODE_RAINBOW, FX_MODE_BREATH, 113,114,115,116,117,118,119,120,121,122,123,124,125,126,127,128};
    const uint8_t levels[] = {0,64,128,192,255};
    const uint32_t colors[] = {0xff0000,0x00ff00,0x0000ff,0xffffff};
    puts("scenario,mode,map,arg,rate,tick,event,speed,requested_b,requested_rgb,call,phase,next,hal_b,r,g,b,hash");
    const auto run = [&](const char *scenario, uint8_t mode, unsigned extent, unsigned arg, unsigned rate, unsigned duration) {
        WS2812FX effect;
        tick = frames = show_delay = 0;
        active_count = 8;
        width = extent; height = extent == 4 ? 2 : extent;
        origin = SpatialSource::User;
        unavailable = false;
        for (unsigned i = 0; i < active_count; ++i) {
            coords[i] = {uint8_t(i % 4 * (width - 1) / 3), uint8_t(i / 4 * (height - 1))};
            pixels[i] = CRGB::Black;
        }
        effect.init(active_count, pixels, false);
        effect.setSpatialSource(acquire);
        effect.setMode(0, mode);
        effect.setRandomSeed(31337);
        effect.ablMilliampsMax = 0;
        unsigned speed = 128, requested_b = 255;
        uint32_t rgb = colors[0];
        if (!strcmp(scenario,"speed")) speed = arg;
        if (!strcmp(scenario,"brightness")) requested_b = arg;
        if (!strcmp(scenario,"rgb")) rgb = colors[arg];
        if (!strcmp(scenario,"pulse")) { speed = 0; requested_b = 0; }
        if (!strcmp(scenario,"rgb_pulse")) speed = 0;
        effect.setSpeed(speed);
        effect.setBrightness(requested_b);
        effect.setColor(0, rgb);
        const auto emit = [&](const char *event) {
            const auto &rt = effect.getSegmentRuntime();
            unsigned r=0,g=0,b=0;
            uint32_t hash=2166136261U;
            for (unsigned i=0;i<active_count;++i) {
                r += (pixels[i].r * brightness + 127U)/255U;
                g += (pixels[i].g * brightness + 127U)/255U;
                b += (pixels[i].b * brightness + 127U)/255U;
                for (uint8_t channel : {pixels[i].r,pixels[i].g,pixels[i].b}) hash=(hash^channel)*16777619U;
            }
            printf("%s,%u,%u,%u,%u,%u,%s,%u,%u,%06x,%u,%u,%u,%u,%u,%u,%u,%08x\n",scenario,mode,extent,arg,rate,tick,event,speed,requested_b,rgb,unsigned(rt.call),unsigned(rt.step),unsigned(rt.next_time),brightness,r,g,b,hash);
        };
        for (tick=0;tick<=duration;tick+=10) {
            bool command = tick == 0;
            if (!strcmp(scenario,"pulse") && (tick==100 || tick==100+arg)) {
                requested_b = tick==100 ? 255 : 0; command=true;
            }
            if (!strcmp(scenario,"rgb_step") && tick==10) { rgb=colors[1]; command=true; }
            if (!strcmp(scenario,"rgb_pulse") && (tick==100 || tick==100+arg)) {
                rgb=tick==100 ? colors[1] : colors[0]; command=true;
            }
            if (!strcmp(scenario,"periodic") && tick && tick%(1000/rate)==0) {
                const bool high = ((tick*arg/1000)%2)==1; // arg = twice modulation frequency
                speed=high?255:0; requested_b=high?255:64; rgb=high?colors[1]:colors[0]; command=true;
            }
            if (!strcmp(scenario,"rapid") && tick && tick%20==0) { speed=(tick/20)%2?255:0; command=true; }
            if (command && tick) {
                effect.setDynamicSpeed(0,speed);
                effect.setDynamicBrightness(requested_b);
                effect.setDynamicColor(0,rgb);
            }
            if (command) emit("command");
            const unsigned before=frames, call=effect.getSegmentRuntime().call;
            assert(spatial_service(effect));
            if (frames!=before) emit(effect.getSegmentRuntime().call!=call?"step":"show");
        }
    };
    for (uint8_t mode : modes) {
        for (uint8_t level : levels) {
            run("speed",mode,4,level,0,4000);
            run("brightness",mode,4,level,0,200);
        }
        for (unsigned color=0;color<4;++color) run("rgb",mode,4,color,0,500);
        run("rgb_step",mode,4,0,0,500);
        run("speed",mode,8,128,0,1000);
    }
    for (uint8_t mode : {uint8_t(0),uint8_t(FX_MODE_RAINBOW),uint8_t(FX_MODE_BREATH),uint8_t(113),uint8_t(119),uint8_t(121),uint8_t(128)}) {
        for (unsigned duration : {50U,100U,200U,500U}) {
            run("pulse",mode,4,duration,0,1000);
            run("rgb_pulse",mode,4,duration,0,1000);
        }
        for (unsigned frequency : {1U,2U,4U,8U})
            for (unsigned rate : {10U,25U,50U}) run("periodic",mode,4,frequency,rate,4000);
        run("rapid",mode,4,0,50,4000);
    }
}

static void modulation_trace()
{
    const uint8_t modes[] = {FX_MODE_STATIC, FX_MODE_RAINBOW, FX_MODE_BREATH,
                             FX_MODE_FLASH_SPARKLE, FX_MODE_SPATIAL_VERTICAL};
    puts("trace,mode,scenario,tick,gap,step,call,next,pixel,brightness");
    for (uint8_t mode : modes) {
        for (unsigned scenario = 0; scenario < 5; ++scenario) {
            WS2812FX effect;
            tick = frames = 0;
            active_count = 8;
            width = height = 8;
            effect.init(active_count, pixels, false);
            effect.setSpatialSource(acquire);
            effect.setMode(0, mode);
            effect.setRandomSeed(31337);
            effect.setColor(0, 0x804020);
            effect.setSpeed(0);
            effect.setBrightness(160);
            unsigned last_frame = 0;
            for (tick = 0; tick <= 900; tick += 10) {
                if (tick && tick % 30 == 0) {
                    const bool odd = (tick / 30) % 2;
                    if (scenario == 1 || scenario == 4) effect.setDynamicSpeed(0, odd ? 64 : 0);
                    if (scenario == 2 || scenario == 4) effect.setDynamicBrightness(odd ? 180 : 160);
                    if (scenario == 3 || scenario == 4) effect.setDynamicColor(0, odd ? 0x208040 : 0x804020);
                }
                const unsigned before = frames;
                assert(effect.service());
                if (frames == before) continue;
                const auto &runtime = effect.getSegmentRuntime();
                std::printf("trace,%u,%u,%u,%u,%u,%u,%u,%02x%02x%02x,%u\n",
                            mode, scenario, tick, tick - last_frame, unsigned(runtime.step),
                            unsigned(runtime.call), unsigned(runtime.next_time),
                            pixels[0].r, pixels[0].g, pixels[0].b, brightness);
                last_frame = tick;
            }
        }
    }
}
#endif
int main()
{
#ifndef TEST_FX_BASELINE
    if (const char *path = std::getenv("FX_AUDIO_2D_REPLAY")) { audio_2d_replay(path); return 0; }
#ifndef AUDIO_2D_OLD
    check_audio_2d_external();
#endif
    if (std::getenv("FX_AUDIO_2D_TRACE")) { audio_2d_trace(); return 0; }
    if (std::getenv("FX_MODULATION_TRACE")) { modulation_trace(); return 0; }
    check_dynamic_output();
    check_dynamic_deadline();
    check_dynamic_phase();
    std::fprintf(stderr, "PASS dynamic output, step deadlines, phase continuity and timer wrap\n");
#endif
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
