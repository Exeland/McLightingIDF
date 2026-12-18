#ifndef LED_MAP_HTTP_TEST_FX_H
#define LED_MAP_HTTP_TEST_FX_H
#include <stdint.h>
#include "../../user_components/WS2812FX-idf/spatial_render.h"
#define WS2812FX_CONTROLLER_MA 100U
struct CRGB {
    uint8_t r, g, b;
    CRGB() = default;
    CRGB(uint8_t red, uint8_t green, uint8_t blue): r(red), g(green), b(blue) {}
    static const CRGB Black;
};
struct CRGBPalette16 {};
using TProgmemPalette16 = int;
struct WS2812FX {
    SpatialRenderer<CRGB> spatial;
    void setSpatialSource(SpatialRenderer<CRGB>::Acquire source) { spatial.setSource(source); }
    uint16_t ablMilliampsMax = 2000;
    uint8_t milliampsPerLed = 55;
    unsigned manual_brightness_writes = 0;
    unsigned dynamic_brightness_writes = 0;
    static bool isSpatialMode(int mode) { return mode >= 113 && mode <= 128; }
    void setMode(int, int) {}
    void setColor(int, int) {}
    void setSpeed(int, int) {}
    void setBrightness(int) { ++manual_brightness_writes; }
    void setDynamicColor(int, int) {}
    void setDynamicSpeed(int, int) {}
    bool external_speed = false, external_rgb = false;
    void setSpatialExternal(int, bool speed, bool rgb) { external_speed = speed; external_rgb = rgb; }
    void pauseSpatialTime(int) {}
    void setDynamicBrightness(int) { ++dynamic_brightness_writes; }
    void init(uint16_t, CRGB *, bool) {}
    void show();
    bool service();
    void trigger();
};
#endif
