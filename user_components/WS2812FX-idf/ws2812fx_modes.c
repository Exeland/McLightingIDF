#include "ws2812fx_modes.h"

/* Compile-time concatenation; preserve the existing WEB contract. */
static const char json_mode_names_en[] =
    "{\"names\":["
#define WS2812FX_FIRST_MODE(id, name, handler, en, ru) "\"" en "\""
#define WS2812FX_MODE(id, name, handler, en, ru) ",\"" en "\""
#include "ws2812fx_modes.def"
#undef WS2812FX_MODE
#undef WS2812FX_FIRST_MODE
    "],\"dimensions\":["
#define WS2812FX_FIRST_MODE(id, name, handler, en, ru) "1"
#define WS2812FX_MODE(id, name, handler, en, ru) ",1"
#define WS2812FX_SPATIAL_MODE(id, name, handler, en, ru) ",2"
#include "ws2812fx_modes.def"
#undef WS2812FX_SPATIAL_MODE
#undef WS2812FX_MODE
#undef WS2812FX_FIRST_MODE
    "]}";

static const char json_mode_names_ru[] =
    "{\"names\":["
#define WS2812FX_FIRST_MODE(id, name, handler, en, ru) "\"" ru "\""
#define WS2812FX_MODE(id, name, handler, en, ru) ",\"" ru "\""
#include "ws2812fx_modes.def"
#undef WS2812FX_MODE
#undef WS2812FX_FIRST_MODE
    "],\"dimensions\":["
#define WS2812FX_FIRST_MODE(id, name, handler, en, ru) "1"
#define WS2812FX_MODE(id, name, handler, en, ru) ",1"
#define WS2812FX_SPATIAL_MODE(id, name, handler, en, ru) ",2"
#include "ws2812fx_modes.def"
#undef WS2812FX_SPATIAL_MODE
#undef WS2812FX_MODE
#undef WS2812FX_FIRST_MODE
    "]}";

const char *ws2812fx_get_modes_json(bool english, size_t *size)
{
    if (size != NULL)
        *size = english ? sizeof(json_mode_names_en) - 1U
                        : sizeof(json_mode_names_ru) - 1U;

    return english ? json_mode_names_en : json_mode_names_ru;
}
