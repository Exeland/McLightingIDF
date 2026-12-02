#ifndef WS2812FX_CONFIG_H
#define WS2812FX_CONFIG_H

#ifndef MAX_NUM_SEGMENTS
#define MAX_NUM_SEGMENTS 1
#endif

// Shared heap budget across all WS2812FX instances and segments.
#ifndef MAX_SEGMENT_DATA
#define MAX_SEGMENT_DATA 2048U
#endif

#ifndef WS2812FX_ABL_MA
#define WS2812FX_ABL_MA 2000U
#endif
#ifndef WS2812FX_LED_MA
#define WS2812FX_LED_MA 55U
#endif
#ifndef WS2812FX_CONTROLLER_MA
#define WS2812FX_CONTROLLER_MA 100U
#endif

#endif
