/*
  WS2812FX.h - Library for WS2812 LED effects.
  Harm Aldick - 2016
  www.aldick.org
  LICENSE
  The MIT License (MIT)
  Copyright (c) 2016  Harm Aldick
  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to dealf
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

  Modified for WLED
*/

#ifndef WS2812FX_h
#define WS2812FX_h


#include <cstdlib>
#include <new>
#include <type_traits>

#define USE_GET_MILLISECOND_TIMER
#include "ws2812fx_config.h"
#include "ws2812fx_modes.h"

//#include "FastLED.h"
#include "pixeltypes.h"
#include "colorutils.h"
#include "colorpalettes.h"
#include "lib8tion.h"
#include "noise.h"
#include "spatial_render.h"
#include "spatial_effects.h"

// byte exists as std::byte, but that's not included here
typedef uint8_t byte;

#define DEFAULT_BRIGHTNESS (uint8_t)127
#define DEFAULT_MODE       (uint8_t)0
#define DEFAULT_SPEED      (uint8_t)128
#define DEFAULT_COLOR      (uint32_t)0xFFAA00

#ifndef MIN
#define MIN(a,b) ((a)<(b)?(a):(b))
#endif

#ifndef MAX
#define MAX(a,b) ((a)>(b)?(a):(b))
#endif

// The effect call sites bound the intermediate product to signed 32 bits.
static inline int32_t ArduinoMap(int32_t value, int32_t inStart, int32_t inEnd,
                                 int32_t outStart, int32_t outEnd) {
  if (inEnd == inStart) return outStart;
  return outStart + (value - inStart) * (outEnd - outStart) / (inEnd - inStart);
}
#define ArduinoConstrain(amt,low,high) \
  ((amt) < (low) ? (low) : ( (amt)>(high) ? (high) : (amt) ) )
#define ArduinoBitRead(value, bit) \
    (((value) >> (bit)) & 0x01)
#define ArduinoBitSet(value, bit) \
    ((value) |= (1UL << (bit)))
#define ArduinoBitClear(value, bit) \
    ((value) &= ~(1UL << (bit)))
#define ArduinoBitWrite(value, bit, bitvalue) \
    ( bitvalue ? ArduinoBitSet(value, bit) : ArduinoBitClear(value, bit) )


/* Not used in all effects yet */
#define FX_FPS         42
#define FRAMETIME        (1000/FX_FPS)

static_assert(MAX_NUM_SEGMENTS >= 1 && MAX_NUM_SEGMENTS <= 255, "Invalid segment count");
static_assert(MAX_SEGMENT_DATA <= UINT16_MAX, "Segment budget exceeds counter");

#define LED_SKIP_AMOUNT  1
#define MIN_SHOW_DELAY  15

#define NUM_COLORS       3 /* number of colors per segment */
#define SEGMENT          _segments[_segment_index]
#define SEGCOLOR(x)      gamma32(_segments[_segment_index].colors[x])
#define SEGENV           _segment_runtimes[_segment_index]
#define SEGLEN           _virtualSegmentLength
#define SEGACT           SEGMENT.stop
#define SPEED_FORMULA_L  5 + (50*(255 - SEGMENT.speed))/SEGLEN

// some common colors
#define RED        (uint32_t)0xFF0000
#define GREEN      (uint32_t)0x00FF00
#define BLUE       (uint32_t)0x0000FF
#define WHITE      (uint32_t)0xFFFFFF
#define BLACK      (uint32_t)0x000000
#define YELLOW     (uint32_t)0xFFFF00
#define CYAN       (uint32_t)0x00FFFF
#define MAGENTA    (uint32_t)0xFF00FF
#define PURPLE     (uint32_t)0x400080
#define ORANGE     (uint32_t)0xFF3000
#define PINK       (uint32_t)0xFF1493
#define ULTRAWHITE WHITE

// options
// bit    7: segment is in transition mode
// bits 4-6: TBD
// bit    3: mirror effect within segment
// bit    2: segment is on
// bit    1: reverse segment
// bit    0: segment is selected
#define NO_OPTIONS   (uint8_t)0x00
#define TRANSITIONAL (uint8_t)0x80
#define MIRROR       (uint8_t)0x08
#define SEGMENT_ON   (uint8_t)0x04
#define REVERSE      (uint8_t)0x02
#define SELECTED     (uint8_t)0x01
#define IS_TRANSITIONAL ((SEGMENT.options & TRANSITIONAL) == TRANSITIONAL)
#define IS_MIRROR       ((SEGMENT.options & MIRROR      ) == MIRROR      )
#define IS_SEGMENT_ON   ((SEGMENT.options & SEGMENT_ON  ) == SEGMENT_ON  )
#define IS_REVERSE      ((SEGMENT.options & REVERSE     ) == REVERSE     )
#define IS_SELECTED     ((SEGMENT.options & SELECTED    ) == SELECTED    )



class WS2812FX {
  typedef uint16_t (WS2812FX::*mode_ptr)(void);

  // pre show callback
  typedef void (*show_callback)(void);

  // segment parameters
public:
  typedef struct Segment { // 24 bytes
    uint16_t start;
    uint16_t stop; //segment invalid if stop == 0
    uint8_t speed;
    uint8_t intensity;
    uint8_t palette;
    uint8_t mode;
    uint8_t options; //bit pattern: msb first: transitional needspixelstate tbd tbd (paused) on reverse selected
    uint8_t grouping, spacing;
    uint8_t opacity;
    uint32_t colors[NUM_COLORS];
    void setOption(uint8_t n, bool val) {
      if (val) {
        options |= 0x01 << n;
      }
      else {
        options &= ~(0x01 << n);
      }
    }
    bool getOption(uint8_t n) const {
      return ((options >> n) & 0x01);
    }
    bool isSelected() {
      return getOption(0);
    }
    bool isActive() const {
      return stop > start;
    }
    uint16_t length() const {
      return stop - start;
    }
    uint16_t groupLength() const {
      return (grouping ? grouping : 1) + spacing;
    }
    uint16_t virtualLength() const {
      uint16_t groupLen = groupLength();
      if (!isActive()) return 0;
      uint16_t vLength = (length() + groupLen - 1) / groupLen;
      if (options & MIRROR)
        vLength = (vLength + 1) / 2; // divide by 2 if mirror, leave at least a single LED
      return vLength;
    }
  } segment;

  // segment runtime parameters
  typedef struct Segment_runtime {
    enum class SpeedTiming : uint8_t {
      Fixed, Spatial, Sparkle, StrobePause, Android, Chase, ChaseRandom, LightningPause
    };

    uint32_t next_time = 0;
    uint32_t step = 0;
    uint32_t call = 0;
    uint16_t aux0 = 0;
    uint16_t aux1 = 0;
    uint16_t seed = 1337;
    uint16_t rng = 1337;
    float effectState = 0;
    uint8_t *data = nullptr;
    bool scheduled = false;
    bool allocationFailed = false;
    bool repaintStatic = false;
    SpeedTiming speedTiming = SpeedTiming::Fixed;
    uint8_t timingSample = 0;
    uint16_t intervalMs = 0;
    uint32_t intervalAnchor = 0;
    uint32_t remainingStep = 0;
    uint16_t phaseOffset = 0;
    uint32_t spatialPhase = 0, spatialAnchor = 0;
    uint16_t spatialRate = 0, spatialExtent = 256;
    uint8_t spatialDisplayed = 0;
    bool externalSpeed = false, externalRgb = false, spatialDirty = false;
    bool spatialShown = false, spatialPaused = false, spatialChanged = false;

    Segment_runtime() = default;
    ~Segment_runtime() { deallocateData(); }
    Segment_runtime(const Segment_runtime&) = delete;
    Segment_runtime& operator=(const Segment_runtime&) = delete;

    bool allocateData(uint16_t len);
    template <typename T>
    T* allocateArray(uint16_t count) {
      static_assert(std::is_trivially_destructible<T>::value, "Effect data must be trivially destructible");
      if (count > UINT16_MAX / sizeof(T)) {
        allocationFailed = true;
        return nullptr;
      }
      const uint16_t bytes = count * sizeof(T);
      const bool changed = bytes != _dataLen;
      if (!allocateData(bytes)) return nullptr;
      if (changed) {
        for (uint16_t i = 0; i < count; ++i) new (data + i * sizeof(T)) T{};
      }
      return reinterpret_cast<T*>(data);
    }
    void deallocateData();
    void reset();
    uint16_t dataLength() const { return _dataLen; }

  private:
    uint16_t _dataLen = 0;
  } segment_runtime;

  WS2812FX();
  WS2812FX(const WS2812FX&) = delete;
  WS2812FX& operator=(const WS2812FX&) = delete;
  static uint16_t usedSegmentData() { return _usedSegmentData; }
  using Spatial = SpatialRenderer<CRGB>;
  void setSpatialSource(Spatial::Acquire acquire) { _spatial.setSource(acquire); }
  // Spatial handlers take the coordinated snapshot and its frame interval path.
  static bool isSpatialMode(uint8_t mode) {
    switch (mode) {
#define WS2812FX_MODE(id, name, handler, en, ru)
#define WS2812FX_FIRST_MODE WS2812FX_MODE
#define WS2812FX_SPATIAL_MODE(id, name, handler, en, ru) case FX_MODE_##name: return true;
#include "ws2812fx_modes.def"
#undef WS2812FX_SPATIAL_MODE
#undef WS2812FX_FIRST_MODE
#undef WS2812FX_MODE
      default: return false;
    }
  }
  // False means a due spatial frame was skipped because its snapshot was unavailable.
  bool service();

  // For a scheduled spatial handler. Writes physical logical RGB only;
  // service() still owns show(), and the usual ABL and HAL apply afterwards.
  bool renderSpatial(Spatial::Color color, const void *context)
  {
    return _spatial.render(_leds, _lengthRaw, color, context);
  }

  // countPixels is the full capacity of the borrowed buffer, including any skipped LED.
  // Null/empty disables rendering. An identical binding leaves the effect state intact.

  void
      init(uint16_t countPixels, CRGB *leds, bool skipFirst),
      blur(uint8_t),
      fill(uint32_t),
      fade_out(uint8_t r),
      setMode(uint8_t segid, uint8_t m),
      setColor(uint8_t slot, uint8_t r, uint8_t g, uint8_t b),
      setColor(uint8_t slot, uint32_t c),
      setSpeed(uint32_t s),
      setSpeed(uint8_t slot, uint32_t s),
      setBrightness(uint8_t b),
      setDynamicBrightness(uint8_t brightness),
      setDynamicColor(uint8_t segment, uint32_t primary),
      setDynamicSpeed(uint8_t segment, uint8_t speed),
      setSpatialExternal(uint8_t segment, bool speed, bool rgb),
      pauseSpatialTime(uint8_t segment),
      setRange(uint16_t i, uint16_t i2, uint32_t col),
      setShowCallback(show_callback cb),
      setTransitionMode(bool t),
      trigger(void),
      setRandomSeed(uint16_t seed),
      setSegment(uint8_t n, uint16_t start, uint16_t stop, uint8_t grouping = 0, uint8_t spacing = 0),
      resetSegments(),
      setPixelColor(uint16_t n, uint32_t c),
      setPixelColor(uint16_t n, uint8_t r, uint8_t g, uint8_t b),
      show(void),
      setPixelSegment(uint8_t n);

  bool
      reverseMode = false,      //is the entire LED strip reversed?
      gammaCorrectBri = false,
      gammaCorrectCol = true,
      applyToAllSelected = true,
      segmentsAreIdentical(Segment* a, Segment* b),
      setEffectConfig(uint8_t m, uint8_t s, uint8_t i, uint8_t p);

  uint8_t
      mainSegment = 0,
      paletteFade = 0,
      paletteBlend = 0,
      colorOrder = 0,
      milliampsPerLed = WS2812FX_LED_MA,
      getBrightness(void),
      getMode(void),
      getSpeed(void),
      getModeCount(void),
      getPaletteCount(void),
      getMaxSegments(void),
      getMainSegmentId(void),
      gamma8(uint8_t),
      get_random_wheel_index(uint8_t);

  uint16_t
      ablMilliampsMax = WS2812FX_ABL_MA,
      currentMilliamps = 0,
      triwave16(uint16_t);

  uint32_t
      now = 0,
      timebase = 0,
      color_wheel(uint8_t),
      color_from_palette(uint16_t, bool mapping, bool wrap, uint8_t mcol, uint8_t pbri = 255),
      color_blend(uint32_t,uint32_t,uint8_t),
      gamma32(uint32_t),
      getLastShow(void),
      getPixelColor(uint16_t),
      getColor(void);

  WS2812FX::Segment&
      getSegment(uint8_t n);

  const WS2812FX::Segment_runtime&
      getSegmentRuntime(void);

  WS2812FX::Segment*
      getSegments(void);

#define WS2812FX_MODE(id, name, handler, en, ru) uint16_t handler();
#define WS2812FX_FIRST_MODE WS2812FX_MODE
#include "ws2812fx_modes.def"
#undef WS2812FX_FIRST_MODE
#undef WS2812FX_MODE

  private:

  uint32_t crgb_to_col(CRGB fastled);
  CRGB col_to_crgb(uint32_t);
  CRGBPalette16 currentPalette;
  CRGBPalette16 targetPalette;

  CRGB *_leds = nullptr;
  Spatial _spatial;
  bool renderSpatial(uint8_t mode, uint8_t phase, bool *changed = nullptr);
  uint16_t spatialStep();
  void advanceSpatial(segment_runtime &runtime, uint32_t nowUp);
  void updateSpatialRate(segment_runtime &runtime, const segment &seg);
  static CRGB spatial_color(const SpatialFrame &, uint8_t x, uint8_t y, const void *context);
  static uint32_t rainbow_wheel(uint8_t pos);
  uint16_t _length = 0;
  uint16_t _lengthRaw = 0;
  uint16_t _virtualSegmentLength = 0;
  uint8_t _brightness = DEFAULT_BRIGHTNESS;
  static uint16_t _usedSegmentData;

  uint16_t random16() {
    SEGENV.rng = SEGENV.rng * 2053 + 13849;
    return SEGENV.rng;
  }
  uint16_t random16(uint16_t limit) {
    return (static_cast<uint32_t>(random16()) * limit) >> 16;
  }
  uint16_t random16(uint16_t start, uint16_t limit) { return start + random16(limit - start); }
  uint8_t random8() {
    const uint16_t value = random16();
    return static_cast<uint8_t>((value >> 8) + (value & 255));
  }
  uint8_t random8(uint8_t limit) { return (random8() * limit) >> 8; }
  uint8_t random8(uint8_t start, uint8_t limit) { return start + random8(limit - start); }

  void load_gradient_palette(uint8_t);
  void handle_palette(void);

  bool _skipFirstMode = false;
  bool _triggered = false;
  bool _showRequested = false;
  bool _hasShown = false;
  bool _hasEffectShown = false;
  bool _pixelSegment = false;

  static const mode_ptr _mode[MODE_COUNT];

  show_callback _callback = nullptr;

    // mode helper functions
  uint16_t
      blink(uint32_t, uint32_t, bool strobe, bool),
      candle(bool),
      color_wipe(bool, bool),
      scan(bool),
      theater_chase(uint32_t, uint32_t, bool),
      running_base(bool),
      larson_scanner(bool),
      sinelon_base(bool,bool),
      dissolve(uint32_t),
      chase(uint32_t, uint32_t, uint32_t, bool),
      gradient_base(bool),
      ripple_base(bool),
      police_base(uint32_t, uint32_t, bool),
      running(uint32_t, uint32_t),
      tricolor_chase(uint32_t, uint32_t),
      twinklefox_base(bool),
      spots_base(uint16_t),
      phased_base(uint8_t);

  CRGB twinklefox_one_twinkle(uint32_t ms, uint8_t salt, bool cat);
  CRGB pacifica_one_layer(uint16_t i, CRGBPalette16 &p, uint16_t cistart,
      uint16_t wavescale, uint8_t bri, uint16_t ioff);

  void blendPixelColor(uint16_t n, uint32_t color, uint8_t blend);

  uint32_t _lastPaletteChange = 0;
  uint32_t _lastShow = 0;
  uint32_t _lastEffectShow = 0;

  uint8_t _segment_index = 0;
  uint8_t _segment_index_palette_last = 255;
  uint8_t _loadedGradient = 255;
  segment _segments[MAX_NUM_SEGMENTS] = {};
  segment_runtime _segment_runtimes[MAX_NUM_SEGMENTS];

  int32_t realPixelIndex(uint16_t i);
  int32_t bufferIndex(int32_t i) const;
  bool storeBrightness(uint8_t brightness);
  void showFrame(bool effectFrame);
  uint16_t speedDelay(segment_runtime::SpeedTiming kind, const segment &seg, uint8_t sample = 0) const;
  uint16_t speedDelay(segment_runtime::SpeedTiming kind);
  void scheduleStep(segment_runtime &runtime, uint32_t nowUp, uint16_t delay);
  static uint8_t phaseRate(uint8_t mode, uint8_t speed);

};



const char JSON_palette_names[]  = R"=====([
"Default","* Random Cycle","* Color 1","* Colors 1&2","* Color Gradient","* Colors Only","Party","Cloud","Lava","Ocean",
"Forest","Rainbow","Rainbow Bands","Sunset","Rivendell","Breeze","Red & Blue","Yellowout","Analogous","Splash",
"Pastel","Sunset 2","Beech","Vintage","Departure","Landscape","Beach","Sherbet","Hult","Hult 64",
"Drywet","Jul","Grintage","Rewhi","Tertiary","Fire","Icefire","Cyane","Light Pink","Autumn",
"Magenta","Magred","Yelmag","Yelblu","Orange & Teal","Tiamat","April Night","Orangery","C9","Sakura",
"Aurora","Atlantica"
])=====";

//Segment option byte bits
#define SEG_OPTION_SELECTED       0
#define SEG_OPTION_REVERSED       1
#define SEG_OPTION_ON             2
#define SEG_OPTION_MIRROR         3            //Indicates that the effect will be mirrored within the segment
#define SEG_OPTION_NONUNITY       4            //Indicates that the effect does not use FRAMETIME or needs getPixelColor
#define SEG_OPTION_FREEZE         5            //Segment contents will not be refreshed
#define SEG_OPTION_TRANSITIONAL   7


#endif
