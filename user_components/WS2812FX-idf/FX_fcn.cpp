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
  _triggered = false;
  currentMilliamps = 0;
}

void WS2812FX::service() {
  if (!_length) return;
  const uint32_t nowUp = millis();
  now = nowUp + timebase;
  if (_hasShown && nowUp - _lastShow < MIN_SHOW_DELAY) return;

  const uint8_t previousSegment = _segment_index;
  const bool previousMapping = _pixelSegment;
  bool doShow = _triggered;
  for (uint8_t i = 0; i < MAX_NUM_SEGMENTS; ++i) {
    _segment_index = i;
    if (!SEGMENT.isActive() || SEGMENT.stop > _length) continue;
    if (SEGENV.scheduled && !_triggered && !timeReached(nowUp, SEGENV.next_time)) continue;

    doShow = true;
    uint16_t delay = FRAMETIME;
    if (!SEGMENT.getOption(SEG_OPTION_FREEZE)) {
      _pixelSegment = true;
      _virtualSegmentLength = SEGMENT.virtualLength();
      const uint8_t mode = SEGMENT.mode < MODE_COUNT ? SEGMENT.mode : DEFAULT_MODE;
      handle_palette();
      SEGENV.allocationFailed = false;
      delay = (this->*_mode[mode])();
      if (!SEGENV.allocationFailed && mode != FX_MODE_HALLOWEEN_EYES) ++SEGENV.call;
    }
    SEGENV.scheduled = true;
    SEGENV.next_time = nowUp + MAX(delay, MIN_SHOW_DELAY);
  }
  setPixelSegment(previousMapping ? previousSegment : MAX_NUM_SEGMENTS);
  _triggered = false;
  if (doShow) show();
}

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
  if (!_leds || !_lengthRaw) return;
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
    seg.speed = s;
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
  _segments[slot].speed = static_cast<uint8_t>(s);
  trigger();
}

void WS2812FX::setBrightness(uint8_t b) {
  b = gammaCorrectBri ? gamma8(b) : b;
  if (_brightness == b) return;
  _brightness = b;
  if (b == 0) {
    for (auto& seg : _segments) seg.setOption(SEG_OPTION_FREEZE, false);
  }
  trigger();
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
