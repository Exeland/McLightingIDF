/*
  WS2812FX_fcn.cpp contains all utility functions
  Harm Aldick - 2016
  www.aldick.org
  LICENSE
  The MIT License (MIT)
  Copyright (c) 2016  Harm Aldick
  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:
  The above copyright notice and this permission notice shall be included in
  all copies or substantial portions of the Software.
  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
  THE SOFTWARE.

  Modified heavily for WLED
*/

#include "FX.h"
#include "palettes.h"
#include "../../main/frame_timing.h"

static uint32_t millis() {
  return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

static bool timeReached(uint32_t now, uint32_t deadline) {
  return (now - deadline) < 0x80000000U;
}

// Expanding in ascending ID order makes table indices and JSON order identical.
namespace {
constexpr uint8_t modeIds[] = {
#define WS2812FX_MODE(id, name, handler, en, ru) id,
#define WS2812FX_FIRST_MODE WS2812FX_MODE
#include "ws2812fx_modes.def"
#undef WS2812FX_FIRST_MODE
#undef WS2812FX_MODE
};
constexpr bool sequentialModes(unsigned i) {
  return i == sizeof(modeIds) || (modeIds[i] == i && sequentialModes(i + 1));
}
static_assert(sizeof(modeIds) == MODE_COUNT && sequentialModes(0), "Nonsequential mode IDs");
}

const WS2812FX::mode_ptr WS2812FX::_mode[MODE_COUNT] = {
#define WS2812FX_MODE(id, name, handler, en, ru) &WS2812FX::handler,
#define WS2812FX_FIRST_MODE WS2812FX_MODE
#include "ws2812fx_modes.def"
#undef WS2812FX_FIRST_MODE
#undef WS2812FX_MODE
};

WS2812FX::WS2812FX()
    : currentPalette(CRGB::Black), targetPalette(CloudColors_p) {
  resetSegments();
}

bool WS2812FX::Segment_runtime::allocateData(uint16_t len) {
  if (len == _dataLen) return true;
  if (!len) {
    deallocateData();
    return true;
  }
  const unsigned otherData = WS2812FX::_usedSegmentData - _dataLen;
  if (otherData + len > MAX_SEGMENT_DATA) {
    allocationFailed = true;
    return false;
  }
  void* resized = realloc(data, len);
  if (!resized) {
    allocationFailed = true;
    return false;
  }
  data = static_cast<uint8_t*>(resized);
  memset(data, 0, len);
  _dataLen = len;
  WS2812FX::_usedSegmentData = otherData + len;
  return true;
}

void WS2812FX::Segment_runtime::deallocateData() {
  if (!data) return;
  free(data);
  data = nullptr;
  WS2812FX::_usedSegmentData -= _dataLen;
  _dataLen = 0;
}

void WS2812FX::Segment_runtime::reset() {
  deallocateData();
  next_time = step = call = 0;
  aux0 = aux1 = 0;
  rng = seed;
  effectState = 0;
  scheduled = false;
  allocationFailed = false;
  repaintStatic = false;
  speedTiming = SpeedTiming::Fixed;
  timingSample = 0;
  intervalMs = phaseOffset = 0;
  intervalAnchor = remainingStep = 0;
  spatialPhase = spatialAnchor = spatialRate = spatialDisplayed = 0;
  spatialExtent = 256;
  externalSpeed = externalRgb = spatialDirty = spatialShown = spatialPaused = spatialChanged = false;
}

void WS2812FX::init(uint16_t countPixels, CRGB* leds, bool skipFirst) {
  if (!leds || !countPixels) {
    leds = nullptr;
    countPixels = 0;
    skipFirst = false;
  }
  if (_leds == leds && _lengthRaw == countPixels && _skipFirstMode == skipFirst) return;
  _leds = leds;
  _lengthRaw = countPixels;
  _skipFirstMode = skipFirst;
  _length = countPixels - (skipFirst ? LED_SKIP_AMOUNT : 0);
  if (skipFirst) _leds[0] = CRGB::Black;

  for (uint8_t i = 0; i < MAX_NUM_SEGMENTS; ++i) {
    auto& seg = _segments[i];
    if (i == 0) {
      seg.start = 0;
      seg.stop = _length;
    } else {
      if (seg.stop > _length) seg.stop = _length;
      if (seg.start >= seg.stop) seg.start = seg.stop = 0;
    }
    _segment_runtimes[i].reset();
  }
  setPixelSegment(MAX_NUM_SEGMENTS);
  _segment_index_palette_last = 255;
  _loadedGradient = 255;
  _lastPaletteChange = millis();
  _hasShown = false;
  _hasEffectShown = false;
  _triggered = false;
  _showRequested = false;
  currentMilliamps = 0;
}

namespace {
constexpr uint32_t full_step = 1U << 24;
}

void WS2812FX::scheduleStep(segment_runtime &runtime, uint32_t nowUp, uint16_t delay) {
  runtime.scheduled = true;
  runtime.intervalMs = MAX(delay, MIN_SHOW_DELAY);
  runtime.next_time = nowUp + runtime.intervalMs;
  runtime.intervalAnchor = nowUp;
  runtime.remainingStep = full_step;
}

void WS2812FX::advanceSpatial(segment_runtime &rt, uint32_t nowUp) {
  const uint32_t delta = nowUp - rt.spatialAnchor;
  rt.spatialAnchor = nowUp;
  if (!rt.externalSpeed || rt.spatialPaused) return;
  const uint32_t modulus = uint32_t(rt.spatialExtent) << 16;
  rt.spatialPhase = (rt.spatialPhase + uint64_t(delta) * rt.spatialRate) % modulus;
}

void WS2812FX::updateSpatialRate(segment_runtime &rt, const segment &seg) {
  const bool line = seg.mode == FX_MODE_SPATIAL_LINE_VERTICAL || seg.mode == FX_MODE_SPATIAL_LINE_HORIZONTAL;
  const uint32_t maximum = line ? MIN(2U * rt.spatialExtent, 24U) : 128U;
  const uint32_t minimum = line ? maximum * 8192U : 4U * 65536U;
  const uint32_t range = maximum * 65536U - minimum;
  rt.spatialRate = line && rt.spatialExtent == 1 ? 0 :
      (minimum + (range * seg.speed + 127U) / 255U + 500U) / 1000U;
}

void WS2812FX::pauseSpatialTime(uint8_t slot) {
  if (slot >= MAX_NUM_SEGMENTS) return;
  auto &rt = _segment_runtimes[slot];
  if (rt.externalSpeed && !rt.spatialPaused) advanceSpatial(rt, millis());
  rt.spatialPaused = true;
}

void WS2812FX::setSpatialExternal(uint8_t slot, bool speed, bool rgb) {
  if (slot >= MAX_NUM_SEGMENTS || !isSpatialMode(_segments[slot].mode)) return;
  auto &rt = _segment_runtimes[slot];
  const auto &seg = _segments[slot];
  const uint32_t nowUp = millis();
  if (rt.externalRgb != rgb) {
    rt.externalRgb = rgb;
    rt.spatialDirty = true;
  }
  if (rt.externalSpeed == speed) return;
  if (speed) {
    uint32_t fraction = 0;
    if (rt.spatialShown && rt.scheduled && rt.intervalMs) {
      const uint64_t elapsed = uint64_t(nowUp - rt.intervalAnchor) * full_step / rt.intervalMs;
      const uint32_t left = elapsed < rt.remainingStep ? rt.remainingStep - elapsed : 0;
      fraction = (full_step - left) >> 8;
    }
    rt.spatialPhase = ((uint32_t(rt.spatialDisplayed) << 16) + fraction) % (uint32_t(rt.spatialExtent) << 16);
    rt.spatialAnchor = nowUp;
    updateSpatialRate(rt, seg);
    rt.next_time = nowUp;
  } else {
    advanceSpatial(rt, nowUp);
    const uint32_t fractional = rt.spatialPhase & 65535U;
    rt.step = ((rt.spatialPhase >> 16) + 1U) % rt.spatialExtent;
    rt.speedTiming = segment_runtime::SpeedTiming::Spatial;
    scheduleStep(rt, nowUp, speedDelay(rt.speedTiming, seg));
    rt.remainingStep = (65536U - fractional) << 8;
    rt.next_time = nowUp + (uint64_t(rt.remainingStep) * rt.intervalMs + full_step - 1) / full_step;
  }
  rt.externalSpeed = speed;
  rt.spatialPaused = false;
}

bool WS2812FX::service() {
  if (!_length) return true;
  const uint32_t nowUp = millis();
  now = nowUp + timebase;
  const bool outputReady = !_hasShown || nowUp - _lastShow >= MIN_SHOW_DELAY;
  if ((_hasEffectShown && nowUp - _lastEffectShow < MIN_SHOW_DELAY) ||
      (_triggered && !outputReady)) return true;

  const auto due = [&](uint8_t i) {
    auto &segment = _segments[i];
    const auto &runtime = _segment_runtimes[i];
    return segment.isActive() && segment.stop <= _length &&
           (!runtime.scheduled || _triggered || timeReached(nowUp, runtime.next_time));
  };
  _spatial.beginFrame();
  for (uint8_t i = 0; i < MAX_NUM_SEGMENTS; ++i) {
    auto &segment = _segments[i];
    if (!isSpatialMode(segment.mode) || segment.getOption(SEG_OPTION_FREEZE) || !due(i)) continue;
    if (_spatial.acquire(_lengthRaw)) break;
    for (uint8_t j = 0; j < MAX_NUM_SEGMENTS; ++j) {
      if (!due(j)) continue;
      auto &runtime = _segment_runtimes[j];
      const auto &pending = _segments[j];
      const bool spatial = isSpatialMode(pending.mode);
      runtime.speedTiming = spatial ? segment_runtime::SpeedTiming::Spatial : segment_runtime::SpeedTiming::Fixed;
      if (spatial && runtime.externalSpeed) pauseSpatialTime(j);
      scheduleStep(runtime, nowUp, spatial && !runtime.externalSpeed ? speedDelay(runtime.speedTiming, pending) : FRAMETIME);
    }
    _spatial.endFrame();
    _triggered = false;
    return false;
  }

  const uint8_t previousSegment = _segment_index;
  const bool previousMapping = _pixelSegment;
  bool effectFrame = _triggered;
  bool spareOutput = true;
  for (uint8_t i = 0; i < MAX_NUM_SEGMENTS; ++i) {
    if (!due(i)) {
      const auto &segment = _segments[i];
      if (segment.isActive() && segment.stop <= _length &&
          timeReached(nowUp + MIN_SHOW_DELAY - 1, _segment_runtimes[i].next_time))
        spareOutput = false;
      continue;
    }
    _segment_index = i;

    frame_timing_begin();
    const bool dynamicSpatial = SEGENV.externalSpeed && isSpatialMode(SEGMENT.mode);
    if (!dynamicSpatial) effectFrame = true;
    uint16_t delay = FRAMETIME;
    SEGENV.speedTiming = segment_runtime::SpeedTiming::Fixed;
    if (SEGMENT.getOption(SEG_OPTION_FREEZE) && dynamicSpatial) pauseSpatialTime(i);
    if (!SEGMENT.getOption(SEG_OPTION_FREEZE)) {
      _pixelSegment = true;
      _virtualSegmentLength = SEGMENT.virtualLength();
      const uint8_t mode = SEGMENT.mode < MODE_COUNT ? SEGMENT.mode : DEFAULT_MODE;
      handle_palette();
      SEGENV.allocationFailed = false;
      FRAME_TIMING_STAMP(effect_start);
      delay = (this->*_mode[mode])();
      if (dynamicSpatial && SEGENV.spatialChanged) effectFrame = true;
      SEGENV.repaintStatic = false;
      frame_timing_effect(effect_start);
      if (!SEGENV.allocationFailed && mode != FX_MODE_HALLOWEEN_EYES) ++SEGENV.call;
    }
    if (SEGENV.externalSpeed && isSpatialMode(SEGMENT.mode)) {
      const uint32_t deadline = SEGENV.next_time;
      SEGENV.next_time = !SEGENV.scheduled || !timeReached(nowUp, deadline)
          ? nowUp + FRAMETIME : deadline + ((nowUp - deadline) / FRAMETIME + 1U) * FRAMETIME;
      SEGENV.scheduled = true;
    } else scheduleStep(SEGENV, nowUp, delay);
  }
  // An extra transfer must leave the minimum show window clear for a due step.
  bool repaint = false;
  if (outputReady && (effectFrame || spareOutput)) {
    for (uint8_t i = 0; i < MAX_NUM_SEGMENTS; ++i) {
      const auto &segment = _segments[i];
      auto &runtime = _segment_runtimes[i];
      if ((!runtime.repaintStatic && !runtime.spatialDirty) ||
          !segment.isActive() || segment.stop > _length || segment.getOption(SEG_OPTION_FREEZE))
        continue;
      setPixelSegment(i);
      if (segment.mode == FX_MODE_STATIC && runtime.repaintStatic) {
        fill(SEGCOLOR(0));
        runtime.repaintStatic = false;
        repaint = true;
      } else if (isSpatialMode(segment.mode) && runtime.spatialDirty && runtime.spatialShown) {
        frame_timing_begin();
        FRAME_TIMING_STAMP(repaint_start);
        if (renderSpatial(segment.mode, runtime.spatialDisplayed)) {
          frame_timing_effect(repaint_start);
          runtime.spatialDirty = false;
          repaint = true;
        }
      }
    }
  }
  _spatial.endFrame();
  setPixelSegment(previousMapping ? previousSegment : MAX_NUM_SEGMENTS);
  _triggered = false;
  if (outputReady && (effectFrame || repaint || (spareOutput && _showRequested))) {
    showFrame(effectFrame);
  } else {
    if (effectFrame) _showRequested = true;
    frame_timing_cancel();
  }
  return true;
}

namespace {
CRGB spatial_palette(uint8_t value, const uint32_t (&colors)[4]) {
  const uint16_t position = uint16_t(value) * 3U;
  const uint8_t slot = position >> 8, mix = uint8_t(position);
  const CRGB a(colors[slot]), b(colors[slot + 1]);
  return CRGB(spatial_fx::lerp(a.r, b.r, mix), spatial_fx::lerp(a.g, b.g, mix),
              spatial_fx::lerp(a.b, b.b, mix));
}

CRGB spatial_dim(CRGB color, uint8_t level) {
  const uint16_t scale = level + 1U;
  return CRGB((color.r * scale) >> 8, (color.g * scale) >> 8, (color.b * scale) >> 8);
}

CRGB spatial_fire_color(uint8_t heat) {
  // Use the existing heat palette through yellow, with rounded interpolation.
  const uint8_t slot = heat >> 4, mix = (heat & 15U) << 4;
  const CRGB a(HeatColors_p[slot]), b(HeatColors_p[slot + 1U]);
  return CRGB(spatial_fx::lerp(a.r, b.r, mix), spatial_fx::lerp(a.g, b.g, mix), 0);
}

} // namespace

CRGB WS2812FX::spatial_color(const SpatialFrame &, uint8_t x, uint8_t y, const void *context) {
  const auto &f = *static_cast<const spatial_fx::Frame *>(context);
  using namespace spatial_fx;
  const uint8_t p = f.phase;
  switch (f.effect) {
    case Effect::Fire: {
      const uint16_t u = normalized(x, f.w, 768), v = normalized(y, f.h, 640);
      // The four-cell vertical noise period repeats exactly at phase wrap.
      const uint8_t noise = layer(u, (v + 4U * p) & 1023U, 0, 3);
      const uint16_t fuel = f.h ? v : 640;
      const uint8_t heat = ((192U + noise) * fuel * 3U) >> 12;
      return spatial_fire_color(heat > 160U ? 160U : heat);
    }
    case Effect::Aurora: {
      static constexpr uint32_t colors[] = {0x080d32, 0x6920a8, 0x008ec5, 0x5dff8e};
      const uint8_t u = normalized(x, f.w, 255), v = normalized(y, f.h, 255);
      const uint8_t curtain = sin8(uint8_t(2U * u + p + (sin8(uint8_t(u - p)) >> 1)));
      return spatial_palette(sin8(uint8_t(v + curtain + p)), colors);
    }
    case Effect::Ocean: {
      const uint8_t u = normalized(x, f.w, 255), v = normalized(y, f.h, 255);
      const uint8_t swell = sin8(uint8_t(2U * v - p + (sin8(uint8_t(u + p)) >> 2)));
      const uint8_t foam = sin8(uint8_t(u + 3U * v - 2U * p));
      static constexpr uint32_t colors[] = {0x020d30, 0x0646a4, 0x04b8ae, 0x99ecff};
      return spatial_palette((3U * swell + foam) >> 2, colors);
    }
    case Effect::Sunset: {
      static constexpr uint32_t colors[] = {0x182b75, 0x992775, 0xe43429, 0xff932d};
      const uint8_t u = normalized(x, f.w, 128), v = normalized(y, f.h, 160);
      return spatial_palette(sin8(uint8_t(v + (sin8(uint8_t(u + p)) >> 2) + 32U)), colors);
    }
    case Effect::Plasma: {
      const uint8_t u = normalized(x, f.w, 255), v = normalized(y, f.h, 255);
      const uint16_t field = sin8(uint8_t(u + p)) + sin8(uint8_t(v - p)) +
                             sin8(uint8_t(u + v + 2U * p));
      return CRGB(rainbow_wheel(uint8_t(field >> 1)));
    }
    case Effect::Rings:
    case Effect::Spiral: {
      const int32_t dx = 2 * int32_t(x) - f.w, dy = 2 * int32_t(y) - f.h;
      const uint8_t distance = uint8_t(radius(f, dx, dy, 640) - p);
      if (f.effect == Effect::Rings) {
        const uint8_t band = sin8(distance);
        return spatial_dim(CRGB(0x5ad9ff), band > 192U ? (band - 192U) * 4U : 0U);
      }
      const uint8_t arm = uint8_t(distance - 2U * angle(dx, dy));
      return spatial_dim(CRGB(rainbow_wheel(uint8_t(arm + 96U))), sin8(arm));
    }
    case Effect::Scanner: {
      // Scan along the longer available axis. Both crossings contribute to
      // the trail, including just after reflection at either edge.
      const uint8_t pos = f.w >= f.h ? normalized(x, f.w, 128) : normalized(y, f.h, 128);
      const uint8_t outward = uint8_t(p - pos), inward = uint8_t(p + pos);
      const uint8_t age = outward < inward ? outward : inward;
      const int16_t head = p <= 128U ? p : 256U - p;
      const uint16_t distance = head > pos ? head - pos : pos - head;
      const uint8_t beam = distance < 8U ? 255U - 32U * distance : 0U;
      const uint8_t trail = age < 48U ? 255U - 5U * age : 0U;
      return spatial_dim(CRGB(f.primary), beam > trail ? beam : trail);
    }
    default:
      return CRGB::Black;
  }
}

bool WS2812FX::renderSpatial(uint8_t mode, uint8_t phase, bool *changed) {
  const auto *view = _spatial.acquire(_lengthRaw);
  if (!view) return false;
  const uint16_t offset = _skipFirstMode ? LED_SKIP_AMOUNT : 0;
  const bool line = mode == FX_MODE_SPATIAL_LINE_VERTICAL || mode == FX_MODE_SPATIAL_LINE_HORIZONTAL;
  if (line) {
    struct LineFrame { uint8_t pos; uint32_t color; bool vertical; };
    const bool vertical = mode == FX_MODE_SPATIAL_LINE_VERTICAL;
    const uint16_t extent = vertical ? view->width : view->height;
    const LineFrame frame{uint8_t(MIN(phase, extent - 1U)), SEGCOLOR(0), vertical};
    return _spatial.render(_leds, _lengthRaw, SEGMENT.start + offset, SEGMENT.stop + offset,
        [](const SpatialFrame &, uint8_t x, uint8_t y, const void *context) {
          const auto &lineFrame = *static_cast<const LineFrame *>(context);
          return (lineFrame.vertical ? x : y) == lineFrame.pos ? CRGB(lineFrame.color) : CRGB::Black;
        }, &frame, changed);
  }
  const auto kind = static_cast<spatial_fx::Effect>(mode <= FX_MODE_SPATIAL_NOISE
      ? mode - FX_MODE_SPATIAL_VERTICAL : mode - FX_MODE_SPATIAL_FIRE + 6);
  struct RenderFrame { spatial_fx::Frame geometry; bool tint; };
  const RenderFrame frame{spatial_fx::Frame(kind, phase, view->width, view->height, SEGCOLOR(0)),
                          SEGENV.externalRgb && kind != spatial_fx::Effect::Scanner};
  return _spatial.render(_leds, _lengthRaw, SEGMENT.start + offset, SEGMENT.stop + offset,
      [](const SpatialFrame &view, uint8_t x, uint8_t y, const void *context) {
        const auto &f = *static_cast<const RenderFrame *>(context);
        CRGB c = f.geometry.effect >= spatial_fx::Effect::Fire ? spatial_color(view, x, y, &f.geometry)
            : CRGB(rainbow_wheel(spatial_fx::index(f.geometry, x, y)));
        if (f.tint) {
          const CRGB target(f.geometry.primary);
          const uint8_t m = MAX(c.r, MAX(c.g, c.b));
          c.r = (c.r + (uint16_t(m) * target.r + 127U) / 255U + 1U) / 2U;
          c.g = (c.g + (uint16_t(m) * target.g + 127U) / 255U + 1U) / 2U;
          c.b = (c.b + (uint16_t(m) * target.b + 127U) / 255U + 1U) / 2U;
        }
        return c;
      }, &frame, changed);
}

uint16_t WS2812FX::spatialStep() {
  const auto *view = _spatial.acquire(_lengthRaw);
  if (!view) return speedDelay(segment_runtime::SpeedTiming::Spatial);
  const uint16_t extent = SEGMENT.mode == FX_MODE_SPATIAL_LINE_VERTICAL ? view->width :
      SEGMENT.mode == FX_MODE_SPATIAL_LINE_HORIZONTAL ? view->height : 256;
  const uint32_t nowUp = millis();
  if (SEGENV.externalSpeed) {
    advanceSpatial(SEGENV, nowUp);
    SEGENV.spatialPaused = false;
    if (extent != SEGENV.spatialExtent) {
      SEGENV.spatialPhase = MIN(SEGENV.spatialPhase, (uint32_t(extent) << 16) - 1U);
      SEGENV.spatialExtent = extent;
      updateSpatialRate(SEGENV, SEGMENT);
    }
  } else SEGENV.spatialExtent = extent;
  const uint8_t phase = SEGENV.externalSpeed ? SEGENV.spatialPhase >> 16 : MIN(SEGENV.step, extent - 1U);
  SEGENV.spatialChanged = !SEGENV.spatialShown || SEGENV.spatialDirty;
  if (renderSpatial(SEGMENT.mode, phase, SEGENV.externalSpeed ? &SEGENV.spatialChanged : nullptr)) {
    SEGENV.spatialDisplayed = phase;
    SEGENV.spatialShown = true;
    SEGENV.spatialDirty = false;
    SEGENV.step = (uint16_t(phase) + 1U) % extent;
  }
  return SEGENV.externalSpeed ? FRAMETIME : speedDelay(segment_runtime::SpeedTiming::Spatial);
}

uint16_t WS2812FX::mode_spatial_vertical() { return spatialStep(); }
uint16_t WS2812FX::mode_spatial_horizontal() { return spatialStep(); }
uint16_t WS2812FX::mode_spatial_diagonal() { return spatialStep(); }
uint16_t WS2812FX::mode_spatial_radial() { return spatialStep(); }
uint16_t WS2812FX::mode_spatial_rotation() { return spatialStep(); }
uint16_t WS2812FX::mode_spatial_noise() { return spatialStep(); }

uint16_t WS2812FX::mode_spatial_fire() { return spatialStep(); }
uint16_t WS2812FX::mode_spatial_aurora() { return spatialStep(); }
uint16_t WS2812FX::mode_spatial_ocean() { return spatialStep(); }
uint16_t WS2812FX::mode_spatial_sunset() { return spatialStep(); }
uint16_t WS2812FX::mode_spatial_plasma() { return spatialStep(); }
uint16_t WS2812FX::mode_spatial_rings() { return spatialStep(); }
uint16_t WS2812FX::mode_spatial_spiral() { return spatialStep(); }
uint16_t WS2812FX::mode_spatial_scanner() { return spatialStep(); }

uint16_t WS2812FX::mode_spatial_line_vertical() { return spatialStep(); }
uint16_t WS2812FX::mode_spatial_line_horizontal() { return spatialStep(); }

void WS2812FX::setPixelColor(uint16_t n, uint32_t c) {
  uint8_t r = (c >> 16);
  uint8_t g = (c >>  8);
  uint8_t b =  c       ;
  setPixelColor(n, r, g, b);
}

// A negative result means the logical coordinate has no physical pixel.
int32_t WS2812FX::realPixelIndex(uint16_t i) {
  if (!_leds) return -1;
  if (!_pixelSegment) return i < _length ? i : -1;
  if (i >= SEGLEN || SEGMENT.stop > _length) return -1;
  const int32_t offset = static_cast<int32_t>(i) * SEGMENT.groupLength();
  if (!IS_REVERSE) return SEGMENT.start + offset;
  const int32_t last = IS_MIRROR ? (SEGMENT.length() - 1) / 2 : SEGMENT.length() - 1;
  return SEGMENT.start + last - offset;
}

int32_t WS2812FX::bufferIndex(int32_t i) const {
  if (i < 0 || i >= _length) return -1;
  if (reverseMode) i = _length - 1 - i;
  i += _skipFirstMode ? LED_SKIP_AMOUNT : 0;
  return i < _lengthRaw ? i : -1;
}

void WS2812FX::setPixelColor(uint16_t i, uint8_t r, uint8_t g, uint8_t b) {
  const int32_t first = realPixelIndex(i);
  if (first < 0) return;
  CRGB color(r, g, b);
  if (!_pixelSegment) {
    const int32_t index = bufferIndex(first);
    if (index >= 0) _leds[index] = color;
    return;
  }
  if (!IS_SEGMENT_ON) color = CRGB::Black;
  else if (SEGMENT.opacity < 255) color.nscale8(SEGMENT.opacity);

  const unsigned grouping = SEGMENT.grouping ? SEGMENT.grouping : 1;
  const int32_t stop = IS_MIRROR
      ? SEGMENT.start + (SEGMENT.length() + 1) / 2
      : SEGMENT.stop;
  for (unsigned j = 0; j < grouping; ++j) {
    const int32_t offset = static_cast<int32_t>(j);
    const int32_t pixel = first + (IS_REVERSE ? -offset : offset);
    if (pixel < SEGMENT.start || pixel >= stop) break;
    const int32_t index = bufferIndex(pixel);
    if (index >= 0) _leds[index] = color;
    if (IS_MIRROR) {
      const int32_t mirror = bufferIndex(static_cast<int32_t>(SEGMENT.start) + SEGMENT.stop - 1 - pixel);
      if (mirror >= 0) _leds[mirror] = color;
    }
  }
}

extern void hal_setBrightness(uint8_t scale);
extern void hal_show(void);

void WS2812FX::show(void) {
  showFrame(true);
}

void WS2812FX::showFrame(bool effectFrame) {
  if (!_leds || !_lengthRaw) {
    frame_timing_cancel();
    return;
  }
  _showRequested = false;
  frame_timing_begin();
  if (_callback) _callback();

  // Estimate current from full-scale RGB, an idle milliamp per pixel and controller draw.
  uint8_t brightness = _brightness;
  currentMilliamps = 0;
  if (ablMilliampsMax && milliampsPerLed) {
    const uint32_t idle = WS2812FX_CONTROLLER_MA + static_cast<uint32_t>(_lengthRaw);
    const uint32_t unitsPerMa = 195075U / (milliampsPerLed == 255 ? 12U : milliampsPerLed);
    const uint32_t available = ablMilliampsMax > idle ? ablMilliampsMax - idle : 0;
    uint32_t power = 0;
    for (uint16_t i = _skipFirstMode ? LED_SKIP_AMOUNT : 0; i < _lengthRaw; ++i) {
      const CRGB& c = _leds[i];
      power += milliampsPerLed == 255 ? 3U * MAX(MAX(c.r, c.g), c.b) : c.r + c.g + c.b;
    }
    if (power) {
      const uint64_t allowed = available <= UINT32_MAX / unitsPerMa
          ? available * unitsPerMa / power
          : static_cast<uint64_t>(available) * unitsPerMa / power;
      if (allowed < brightness) brightness = allowed;
    }
    // Divide before multiplying when the full-size physical buffer could overflow.
    const uint32_t estimated = idle + (power / unitsPerMa) * brightness +
                               ((power % unitsPerMa) * brightness) / unitsPerMa;
    currentMilliamps = MIN(estimated, UINT16_MAX);
  }
  hal_setBrightness(brightness);
  hal_show();
  _lastShow = millis();
  _hasShown = true;
  if (effectFrame) {
    _lastEffectShow = _lastShow;
    _hasEffectShown = true;
  }
}

void WS2812FX::setRandomSeed(uint16_t seed) {
  for (uint8_t i = 0; i < MAX_NUM_SEGMENTS; ++i) {
    _segment_runtimes[i].seed = _segment_runtimes[i].rng = seed + i;
  }
}

void WS2812FX::trigger() {
  _triggered = true;
}

void WS2812FX::setMode(uint8_t segid, uint8_t m) {
  if (segid >= MAX_NUM_SEGMENTS) return;
   
  if (m >= MODE_COUNT) m = DEFAULT_MODE;

  if (_segments[segid].mode != m) 
  {
    _segment_runtimes[segid].reset();
    _segments[segid].mode = m;
  }
}

uint8_t WS2812FX::getModeCount()
{
  return MODE_COUNT;
}

uint8_t WS2812FX::getPaletteCount()
{
  return 13 + GRADIENT_PALETTE_COUNT;
}

//TODO transitions


bool WS2812FX::setEffectConfig(uint8_t m, uint8_t s, uint8_t in, uint8_t p) {

  const uint8_t main = getMainSegmentId();
  bool hasSelected = false;
  if (applyToAllSelected) {
    for (auto& seg : _segments) hasSelected |= seg.isActive() && seg.isSelected();
  }
  bool changed = false;
  m = m < MODE_COUNT ? m : DEFAULT_MODE;
  for (uint8_t index = 0; index < MAX_NUM_SEGMENTS; ++index) {
    auto& seg = _segments[index];
    if (hasSelected ? !(seg.isActive() && seg.isSelected()) : index != main) continue;
    changed |= seg.mode != m || seg.speed != s || seg.intensity != in || seg.palette != p;
    if (seg.mode == m) setDynamicSpeed(index, s);
    else seg.speed = s;
    seg.intensity = in;
    seg.palette = p;
    setMode(index, m);
  }
  if (changed) trigger();
  return changed;
}

void WS2812FX::setColor(uint8_t slot, uint8_t r, uint8_t g, uint8_t b) {
  setColor(slot, ((uint32_t)r << 16) | ((uint32_t)g << 8) | b);
}

void WS2812FX::setColor(uint8_t slot, uint32_t c) {
  if (slot >= NUM_COLORS) return;

  bool applied = false;
  
  if (applyToAllSelected) {
    for (uint8_t i = 0; i < MAX_NUM_SEGMENTS; i++)
    {
      if (_segments[i].isActive() && _segments[i].isSelected()) {
        _segments[i].colors[slot] = c & WHITE;
        applied = true;
      }
    }
  }

  if (!applied) _segments[getMainSegmentId()].colors[slot] = c & WHITE;
  trigger();
}

void WS2812FX::setSpeed(uint32_t s) {
  setSpeed(getMainSegmentId(), s);
}

void WS2812FX::setSpeed(uint8_t slot, uint32_t s) {
  if (slot >= MAX_NUM_SEGMENTS || s > UINT8_MAX) return;
  if (_segments[slot].speed == s) return;
  setDynamicSpeed(slot, static_cast<uint8_t>(s));
  trigger();
}

bool WS2812FX::storeBrightness(uint8_t b) {
  b = gammaCorrectBri ? gamma8(b) : b;
  if (_brightness == b) return false;
  _brightness = b;
  return true;
}

void WS2812FX::setBrightness(uint8_t b) {
  if (!storeBrightness(b)) return;
  if (_brightness == 0) {
    for (auto& seg : _segments) seg.setOption(SEG_OPTION_FREEZE, false);
  }
  trigger();
}

void WS2812FX::setDynamicBrightness(uint8_t b) {
  if (storeBrightness(b)) _showRequested = true;
}

void WS2812FX::setDynamicColor(uint8_t slot, uint32_t primary) {
  if (slot >= MAX_NUM_SEGMENTS) return;
  auto &segment = _segments[slot];
  primary &= WHITE;
  if (segment.colors[0] == primary) return;
  segment.colors[0] = primary;
  if (segment.mode == FX_MODE_STATIC) _segment_runtimes[slot].repaintStatic = true;
  if (_segment_runtimes[slot].externalRgb) _segment_runtimes[slot].spatialDirty = true;
}

uint8_t WS2812FX::phaseRate(uint8_t mode, uint8_t speed) {
  if (mode == FX_MODE_RAINBOW) return (speed >> 2) + 2;
  if (mode == FX_MODE_BREATH) return (speed >> 3) + 10;
  return 0;
}

uint16_t WS2812FX::speedDelay(segment_runtime::SpeedTiming kind, const segment &seg, uint8_t sample) const {
  const uint16_t inverse = 255 - seg.speed;
  using Timing = segment_runtime::SpeedTiming;
  switch (kind) {
    case Timing::Spatial: return spatial_fx::interval(seg.speed, FRAMETIME, MIN_SHOW_DELAY);
    case Timing::Sparkle: return 20 + inverse;
    case Timing::StrobePause: return 50 + 20 * inverse;
    case Timing::Android: return 3 + 8U * inverse / seg.virtualLength();
    case Timing::Chase: return 10 + 30U * inverse / seg.virtualLength();
    case Timing::ChaseRandom: return 1 + 10U * inverse / seg.virtualLength();
    case Timing::LightningPause: return 100 * ((sample * inverse) >> 8);
    default: return FRAMETIME;
  }
}

uint16_t WS2812FX::speedDelay(segment_runtime::SpeedTiming kind) {
  SEGENV.speedTiming = kind;
  return speedDelay(kind, SEGMENT, SEGENV.timingSample);
}

void WS2812FX::setDynamicSpeed(uint8_t slot, uint8_t speed) {
  if (slot >= MAX_NUM_SEGMENTS) return;
  auto &segment = _segments[slot];
  if (segment.speed == speed) return;
  auto &runtime = _segment_runtimes[slot];
  const uint32_t nowUp = millis();
  // Keep the 16-bit phase identical on both sides of the rate change.
  const uint32_t rateChange = uint32_t(phaseRate(segment.mode, segment.speed)) - phaseRate(segment.mode, speed);
  if (runtime.call) runtime.phaseOffset += (nowUp + timebase) * rateChange;
  if (runtime.externalSpeed) {
    advanceSpatial(runtime, nowUp);
    segment.speed = speed;
    updateSpatialRate(runtime, segment);
    return;
  }
  segment.speed = speed;
  if (!segment.isActive() || !runtime.scheduled ||
      runtime.speedTiming == segment_runtime::SpeedTiming::Fixed ||
      timeReached(nowUp, runtime.next_time))
    return;

  const uint16_t delay = MAX(speedDelay(runtime.speedTiming, segment, runtime.timingSample), MIN_SHOW_DELAY);
  if (delay == runtime.intervalMs) return;
  const uint32_t elapsed = uint64_t(nowUp - runtime.intervalAnchor) * full_step / runtime.intervalMs;
  runtime.remainingStep = elapsed < runtime.remainingStep ? runtime.remainingStep - elapsed : 0;
  runtime.intervalAnchor = nowUp;
  runtime.intervalMs = delay;
  const uint32_t wait = (uint64_t(runtime.remainingStep) * delay + full_step - 1) / full_step;
  runtime.next_time = nowUp + wait;
}

uint8_t WS2812FX::getMode(void) {
  return _segments[getMainSegmentId()].mode;
}

uint8_t WS2812FX::getSpeed(void) {
  return _segments[getMainSegmentId()].speed;
}

uint8_t WS2812FX::getBrightness(void) {
  return _brightness;
}

uint8_t WS2812FX::getMaxSegments(void) {
  return MAX_NUM_SEGMENTS;
}

uint8_t WS2812FX::getMainSegmentId(void) {
  if (mainSegment >= MAX_NUM_SEGMENTS) return 0;
  if (_segments[mainSegment].isActive()) return mainSegment;
  for (uint8_t i = 0; i < MAX_NUM_SEGMENTS; i++) //get first active
  {
    if (_segments[i].isActive()) return i;
  }
  return 0;
}

uint32_t WS2812FX::getColor(void) {
  return _segments[getMainSegmentId()].colors[0];
}

uint32_t WS2812FX::getPixelColor(uint16_t i)
{
  const int32_t index = bufferIndex(realPixelIndex(i));
  return index < 0 ? 0 : crgb_to_col(_leds[index]);
}

WS2812FX::Segment& WS2812FX::getSegment(uint8_t id) {
  if (id >= MAX_NUM_SEGMENTS) return _segments[0];
  return _segments[id];
}

const WS2812FX::Segment_runtime& WS2812FX::getSegmentRuntime(void) {
  return SEGENV;
}

WS2812FX::Segment* WS2812FX::getSegments(void) {
  return _segments;
}

uint32_t WS2812FX::getLastShow(void) {
  return _lastShow;
}

/*
** n: which segment
** CRGB - beginning of the RGB array
** --- wtf: what exactly do i1 and i2 mean, if start and stop are already set?
*/

void WS2812FX::setSegment(uint8_t n, uint16_t i1, uint16_t i2, uint8_t grouping, uint8_t spacing) {
  if (n >= MAX_NUM_SEGMENTS) return;
  Segment& seg = _segments[n];

  i2 = MIN(i2, _length);
  if (i1 >= i2) i1 = i2 = 0;
  if (!grouping) {
    grouping = seg.grouping ? seg.grouping : 1;
    spacing = seg.spacing;
  }
  if (seg.start == i1 && seg.stop == i2 && seg.grouping == grouping && seg.spacing == spacing)
    return;

  for (uint32_t i = seg.start; i < seg.stop && i < _length; ++i) {
    const int32_t index = bufferIndex(i);
    if (index >= 0) _leds[index] = CRGB::Black;
  }
  seg.start = i1;
  seg.stop = i2;
  seg.grouping = grouping;
  seg.spacing = spacing;
  _segment_runtimes[n].reset();
  if (n == mainSegment && !seg.isActive()) mainSegment = getMainSegmentId();
  if (_pixelSegment && n == _segment_index) setPixelSegment(n);
  trigger();
}

void WS2812FX::resetSegments() {
  mainSegment = 0;
  for (auto& seg : _segments) seg = Segment{};
  _segment_index = 0;
  _segments[0].mode = DEFAULT_MODE;
  _segments[0].colors[0] = DEFAULT_COLOR;
  _segments[0].start = 0;
  _segments[0].speed = DEFAULT_SPEED;
  _segments[0].intensity = 128;
  _segments[0].stop = _length;
  _segments[0].grouping = 1;
  _segments[0].setOption(SEG_OPTION_SELECTED, 1);
  _segments[0].setOption(SEG_OPTION_ON, 1);
  _segments[0].opacity = 255;

  for (uint16_t i = 1; i < MAX_NUM_SEGMENTS; i++)
  {
    _segments[i].colors[0] = color_wheel(i*51);
    _segments[i].grouping = 1;
    _segments[i].setOption(SEG_OPTION_ON, 1);
    _segments[i].opacity = 255;
    _segment_runtimes[i].reset();
  }
  _segment_runtimes[0].reset();
  setPixelSegment(_pixelSegment ? 0 : MAX_NUM_SEGMENTS);
  trigger();
}

//After this function is called, setPixelColor() will use that segment (offsets, grouping, ... will apply)
void WS2812FX::setPixelSegment(uint8_t n)
{
  _pixelSegment = n < MAX_NUM_SEGMENTS;
  _segment_index = _pixelSegment ? n : 0;
  _virtualSegmentLength = _pixelSegment ? SEGMENT.virtualLength() : 0;
}

void WS2812FX::setRange(uint16_t i, uint16_t i2, uint32_t col) {
  const uint16_t limit = _pixelSegment ? SEGLEN : _length;
  const uint16_t first = MIN(i, i2);
  const uint16_t last = MAX(i, i2);
  for (uint32_t x = first; x <= last && x < limit; ++x) setPixelColor(x, col);
}

void WS2812FX::setShowCallback(show_callback cb)
{
  _callback = cb;
}

void WS2812FX::setTransitionMode(bool t)
{
  const uint32_t deadline = millis() + 20;
  for (uint8_t i = 0; i < MAX_NUM_SEGMENTS; ++i) {
    auto& seg = _segments[i];
    auto& runtime = _segment_runtimes[i];
    seg.setOption(SEG_OPTION_TRANSITIONAL, t);
    if (t && seg.mode == FX_MODE_STATIC && runtime.scheduled &&
        timeReached(runtime.next_time, deadline)) runtime.next_time = deadline;
  }
}

/*
 * color blend function - returns color code
 */
uint32_t WS2812FX::color_blend(uint32_t color1, uint32_t color2, uint8_t blend) {
  if(blend == 0)   return color1 & WHITE;
  if(blend == 255) return color2 & WHITE;

  uint32_t r1 = (color1 >> 16) & 0xff;
  uint32_t g1 = (color1 >>  8) & 0xff;
  uint32_t b1 =  color1        & 0xff;

  uint32_t r2 = (color2 >> 16) & 0xff;
  uint32_t g2 = (color2 >>  8) & 0xff;
  uint32_t b2 =  color2        & 0xff;

  uint32_t r3 = ((r2 * blend) + (r1 * (255 - blend))) >> 8;
  uint32_t g3 = ((g2 * blend) + (g1 * (255 - blend))) >> 8;
  uint32_t b3 = ((b2 * blend) + (b1 * (255 - blend))) >> 8;

  return ((r3 << 16) | (g3 << 8) | (b3));
}

/*
 * Fills segment with color
 */
void WS2812FX::fill(uint32_t c) {
  for(uint16_t i = 0; i < SEGLEN; i++) {
    setPixelColor(i, c);
  }
}

/*
 * Blends the specified color with the existing pixel color.
 */
void WS2812FX::blendPixelColor(uint16_t n, uint32_t color, uint8_t blend)
{
  setPixelColor(n, color_blend(getPixelColor(n), color, blend));
}

/*
 * fade out function, higher rate = quicker fade
 */
void WS2812FX::fade_out(uint8_t rate) {
  rate = (255-rate) >> 1;
  float mappedRate = float(rate) +1.1;

  const uint32_t target = SEGCOLOR(1);
  int r2 = (target >> 16) & 0xff;
  int g2 = (target >>  8) & 0xff;
  int b2 =  target        & 0xff;

  for(uint16_t i = 0; i < SEGLEN; i++) {
    const uint32_t color = getPixelColor(i);
    int r1 = (color >> 16) & 0xff;
    int g1 = (color >>  8) & 0xff;
    int b1 =  color        & 0xff;

    int rdelta = (r2 - r1) / mappedRate;
    int gdelta = (g2 - g1) / mappedRate;
    int bdelta = (b2 - b1) / mappedRate;

    // if fade isn't complete, make sure delta is at least 1 (fixes rounding issues)
    rdelta += (r2 == r1) ? 0 : (r2 > r1) ? 1 : -1;
    gdelta += (g2 == g1) ? 0 : (g2 > g1) ? 1 : -1;
    bdelta += (b2 == b1) ? 0 : (b2 > b1) ? 1 : -1;

    setPixelColor(i, r1 + rdelta, g1 + gdelta, b1 + bdelta);
  }
}

/*
 * blurs segment content, source: FastLED colorutils.cpp
 */
void WS2812FX::blur(uint8_t blur_amount)
{
  uint8_t keep = 255 - blur_amount;
  uint8_t seep = blur_amount >> 1;
  CRGB carryover = CRGB::Black;
  for(uint16_t i = 0; i < SEGLEN; i++)
  {
    CRGB cur = col_to_crgb(getPixelColor(i));
    CRGB part = cur;
    part.nscale8(seep);
    cur.nscale8(keep);
    cur += carryover;
    if(i > 0) {
      uint32_t c = getPixelColor(i-1);
      uint8_t r = (c >> 16 & 0xFF);
      uint8_t g = (c >> 8  & 0xFF);
      uint8_t b = (c       & 0xFF);
      setPixelColor(i-1, qadd8(r, part.red), qadd8(g, part.green), qadd8(b, part.blue));
    }
    setPixelColor(i,cur.red, cur.green, cur.blue);
    carryover = part;
  }
}

uint16_t WS2812FX::triwave16(uint16_t in)
{
  if (in < 0x8000) return in *2;
  return 0xFFFF - (in - 0x8000)*2;
}

/*
 * Put a value 0 to 255 in to get a color value.
 * The colours are a transition r -> g -> b -> back to r
 * Inspired by the Adafruit examples.
 * In FastLED terms, the return value is a 'colorCode' and can be used with 'setColorCode'
 */
uint32_t WS2812FX::color_wheel(uint8_t pos) {
  if (SEGMENT.palette) return color_from_palette(pos, false, true, 0);
  return rainbow_wheel(pos);
}

uint32_t WS2812FX::rainbow_wheel(uint8_t pos) {
  pos = 255 - pos;
  if(pos < 85) {
    return ((uint32_t)(255 - pos * 3) << 16) | ((uint32_t)(0) << 8) | (pos * 3);
  } else if(pos < 170) {
    pos -= 85;
    return ((uint32_t)(0) << 16) | ((uint32_t)(pos * 3) << 8) | (255 - pos * 3);
  } else {
    pos -= 170;
    return ((uint32_t)(pos * 3) << 16) | ((uint32_t)(255 - pos * 3) << 8) | (0);
  }
}


/*
 * Returns a new, random wheel index with a minimum distance of 42 from pos.
 */
uint8_t WS2812FX::get_random_wheel_index(uint8_t pos) {
  uint8_t r = 0, x = 0, y = 0, d = 0;

  while(d < 42) {
    r = random8();
    x = abs(pos - r);
    y = 255 - x;
    d = MIN(x, y);
  }
  return r;
}


uint32_t WS2812FX::crgb_to_col(CRGB fastled)
{
  return (((uint32_t)fastled.red << 16) | ((uint32_t)fastled.green << 8) | fastled.blue);
}


CRGB WS2812FX::col_to_crgb(uint32_t color)
{
  CRGB fastled_col;
  fastled_col.red =   (color >> 16 & 0xFF);
  fastled_col.green = (color >> 8  & 0xFF);
  fastled_col.blue =  (color       & 0xFF);
  return fastled_col;
}


static uint32_t readGradientStop(const uint8_t* bytes) {
#if defined(__XTENSA__)
  // Volatile keeps GCC from narrowing the aligned flash read to a byte load.
  typedef uint32_t FlashWord __attribute__((may_alias));
  return *reinterpret_cast<const volatile FlashWord*>(bytes);
#else
  return uint32_t(bytes[0]) | (uint32_t(bytes[1]) << 8) |
         (uint32_t(bytes[2]) << 16) | (uint32_t(bytes[3]) << 24);
#endif
}

void WS2812FX::load_gradient_palette(uint8_t index) {
  const auto& gradient = gGradientPalettes[MIN(index, GRADIENT_PALETTE_COUNT - 1)];
  const uint8_t* data = gradient.bytes;
  const size_t count = gradient.size / 4;
  uint32_t previous = readGradientStop(data);
  if ((previous & 255) != 0) {
    targetPalette = PartyColors_p;
    return;
  }

  int lastSlot = -1;
  for (size_t i = 1; i < count; ++i) {
    const uint32_t stop = readGradientStop(data + 4 * i);
    const unsigned startIndex = previous & 255;
    const unsigned endIndex = stop & 255;
    if (endIndex < startIndex || (endIndex == 255) != (i + 1 == count)) {
      targetPalette = PartyColors_p;
      return;
    }
    int startSlot = startIndex / 16;
    int endSlot = endIndex / 16;
    // Preserve FastLED's narrow-band interpolation for palettes with few stops.
    if (count < 16 && startSlot <= lastSlot && lastSlot < 15) {
      startSlot = lastSlot + 1;
      endSlot = MAX(startSlot, endSlot);
    }
    const CRGB startColor(previous >> 8, previous >> 16, previous >> 24);
    const CRGB endColor(stop >> 8, stop >> 16, stop >> 24);
    fill_gradient_RGB(targetPalette.entries, startSlot, startColor, endSlot, endColor);
    lastSlot = endSlot;
    previous = stop;
  }
}


/*
 * FastLED palette modes helper function. Limitation: Due to memory reasons, multiple active segments with FastLED will disable the Palette transitions
 */
void WS2812FX::handle_palette(void)
{
  bool singleSegmentMode = (_segment_index == _segment_index_palette_last);
  _segment_index_palette_last = _segment_index;

  uint8_t paletteIndex = SEGMENT.palette;
  if (paletteIndex == 0) //default palette. Differs depending on effect
  {
    switch (SEGMENT.mode)
    {
      case FX_MODE_FIRE_2012  : paletteIndex = 35; break; //heat palette
      case FX_MODE_COLORWAVES : paletteIndex = 26; break; //landscape 33
      case FX_MODE_FILLNOISE8 : paletteIndex =  9; break; //ocean colors
      case FX_MODE_NOISE16_1  : paletteIndex = 20; break; //Drywet
      case FX_MODE_NOISE16_2  : paletteIndex = 43; break; //Blue cyan yellow
      case FX_MODE_NOISE16_3  : paletteIndex = 35; break; //heat palette
      case FX_MODE_NOISE16_4  : paletteIndex = 26; break; //landscape 33
      case FX_MODE_GLITTER    : paletteIndex = 11; break; //rainbow colors
      case FX_MODE_SUNRISE    : paletteIndex = 35; break; //heat palette
      case FX_MODE_FLOW       : paletteIndex =  6; break; //party
    }
  }
  if (SEGMENT.mode >= FX_MODE_METEOR && paletteIndex == 0) paletteIndex = 4;
  
  paletteIndex = MIN(paletteIndex, getPaletteCount() - 1);
  if (paletteIndex < 13) _loadedGradient = 255;
  switch (paletteIndex)
  {
    case 0: //default palette. Exceptions for specific effects above
      targetPalette = PartyColors_p; break;
    case 1: {//periodically replace palette with a random one. Doesn't work with multiple FastLED segments
      if (!singleSegmentMode)
      {
        targetPalette = PartyColors_p; break; //fallback
      }
      if (millis() - _lastPaletteChange > 1000 + ((uint32_t)(255-SEGMENT.intensity))*100)
      {
        targetPalette = CRGBPalette16(
                        CHSV(random8(), 255, random8(128, 255)),
                        CHSV(random8(), 255, random8(128, 255)),
                        CHSV(random8(), 192, random8(128, 255)),
                        CHSV(random8(), 255, random8(128, 255)));
        _lastPaletteChange = millis();
      } break;}
    case 2: {//primary color only
      CRGB prim = col_to_crgb(SEGCOLOR(0));
      targetPalette = CRGBPalette16(prim); break;}
    case 3: {//primary + secondary
      CRGB prim = col_to_crgb(SEGCOLOR(0));
      CRGB sec  = col_to_crgb(SEGCOLOR(1));
      targetPalette = CRGBPalette16(prim,prim,sec,sec); break;}
    case 4: {//primary + secondary + tertiary
      CRGB prim = col_to_crgb(SEGCOLOR(0));
      CRGB sec  = col_to_crgb(SEGCOLOR(1));
      CRGB ter  = col_to_crgb(SEGCOLOR(2));
      targetPalette = CRGBPalette16(ter,sec,prim); break;}
    case 5: {//primary + secondary (+tert if not off), more distinct
      CRGB prim = col_to_crgb(SEGCOLOR(0));
      CRGB sec  = col_to_crgb(SEGCOLOR(1));
      if (SEGCOLOR(2)) {
        CRGB ter = col_to_crgb(SEGCOLOR(2));
        targetPalette = CRGBPalette16(prim,prim,prim,prim,prim,sec,sec,sec,sec,sec,ter,ter,ter,ter,ter,prim);
      } else {
        targetPalette = CRGBPalette16(prim,prim,prim,prim,prim,prim,prim,prim,sec,sec,sec,sec,sec,sec,sec,sec);
      }
      break;}
    case 6: //Party colors
      targetPalette = PartyColors_p; break;
    case 7: //Cloud colors
      targetPalette = CloudColors_p; break;
    case 8: //Lava colors
      targetPalette = LavaColors_p; break;
    case 9: //Ocean colors
      targetPalette = OceanColors_p; break;
    case 10: //Forest colors
      targetPalette = ForestColors_p; break;
    case 11: //Rainbow colors
      targetPalette = RainbowColors_p; break;
    case 12: //Rainbow stripe colors
      targetPalette = RainbowStripeColors_p; break;
    default: //progmem palettes
      if (paletteIndex != _loadedGradient) {
        load_gradient_palette(paletteIndex - 13);
        _loadedGradient = paletteIndex;
      }
      break;
  }
  
  if (singleSegmentMode && paletteFade) //only blend if just one segment uses FastLED mode
  {
    nblendPaletteTowardPalette(currentPalette, targetPalette, 48);
  } else
  {
    currentPalette = targetPalette;
  }
}


/*
 * Gets a single color from the currently selected palette.
 * @param i Palette Index (if mapping is true, the full palette will be SEGLEN long, if false, 255). Will wrap around automatically.
 * @param mapping if true, LED position in segment is considered for color
 * @param wrap FastLED palettes will usally wrap back to the start smoothly. Set false to get a hard edge
 * @param mcol If the default palette 0 is selected, return the standard color 0, 1 or 2 instead. If >2, Party palette is used instead
 * @param pbri Value to scale the brightness of the returned color by. Default is 255. (no scaling)
 * @returns Single color from palette
 */
uint32_t WS2812FX::color_from_palette(uint16_t i, bool mapping, bool wrap, uint8_t mcol, uint8_t pbri)
{
  if (SEGMENT.palette == 0 && mcol < 3) return SEGCOLOR(mcol); //WS2812FX default
  uint8_t paletteIndex = i;
  if (mapping) paletteIndex = SEGLEN > 1 ? (static_cast<uint32_t>(i) * 255) / (SEGLEN - 1) : 0;
  if (!wrap) paletteIndex = scale8(paletteIndex, 240); //cut off blend at palette "end"
  CRGB fastled_col;
  fastled_col = ColorFromPalette( currentPalette, paletteIndex, pbri, (paletteBlend == 3)? NOBLEND:LINEARBLEND);
  return  fastled_col.r*65536 +  fastled_col.g*256 +  fastled_col.b;
}

//@returns `true` if color, mode, speed, intensity and palette match
bool WS2812FX::segmentsAreIdentical(Segment* a, Segment* b)
{
  //if (a->start != b->start) return false;
  //if (a->stop != b->stop) return false;
  for (uint8_t i = 0; i < NUM_COLORS; i++)
  {
    if (a->colors[i] != b->colors[i]) return false;
  }
  if (a->mode != b->mode) return false;
  if (a->speed != b->speed) return false;
  if (a->intensity != b->intensity) return false;
  if (a->palette != b->palette) return false;
  //if (a->getOption(SEG_OPTION_REVERSED) != b->getOption(SEG_OPTION_REVERSED)) return false;
  return true;
}


//gamma 2.4 lookup table used for color correction
const byte gammaT[] = {
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  1,  1,  1,  1,
    1,  1,  1,  1,  1,  1,  1,  1,  1,  2,  2,  2,  2,  2,  2,  2,
    2,  3,  3,  3,  3,  3,  3,  3,  4,  4,  4,  4,  4,  5,  5,  5,
    5,  6,  6,  6,  6,  7,  7,  7,  7,  8,  8,  8,  9,  9,  9, 10,
   10, 10, 11, 11, 11, 12, 12, 13, 13, 13, 14, 14, 15, 15, 16, 16,
   17, 17, 18, 18, 19, 19, 20, 20, 21, 21, 22, 22, 23, 24, 24, 25,
   25, 26, 27, 27, 28, 29, 29, 30, 31, 32, 32, 33, 34, 35, 35, 36,
   37, 38, 39, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 50,
   51, 52, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 66, 67, 68,
   69, 70, 72, 73, 74, 75, 77, 78, 79, 81, 82, 83, 85, 86, 87, 89,
   90, 92, 93, 95, 96, 98, 99,101,102,104,105,107,109,110,112,114,
  115,117,119,120,122,124,126,127,129,131,133,135,137,138,140,142,
  144,146,148,150,152,154,156,158,160,162,164,167,169,171,173,175,
  177,180,182,184,186,189,191,193,196,198,200,203,205,208,210,213,
  215,218,220,223,225,228,231,233,236,239,241,244,247,249,252,255 };

uint8_t WS2812FX::gamma8(uint8_t b)
{
  return gammaT[b];
}

uint32_t WS2812FX::gamma32(uint32_t color)
{
  if (!gammaCorrectCol) return color & WHITE;
  uint8_t r = (color >> 16);
  uint8_t g = (color >>  8);
  uint8_t b =  color;
  r = gammaT[r];
  g = gammaT[g];
  b = gammaT[b];
  return ((r << 16) | (g << 8) | (b));
}

uint16_t WS2812FX::_usedSegmentData = 0;
