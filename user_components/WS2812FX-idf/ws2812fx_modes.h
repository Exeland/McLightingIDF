/*
 * @FilePath: ws2812fx_modes.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-02
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#ifndef WS2812FX_MODES_H
#define WS2812FX_MODES_H

#include <stdbool.h>
#include <stddef.h>

enum
{
#define WS2812FX_MODE(id, name, handler, en, ru) FX_MODE_##name = id,
#define WS2812FX_FIRST_MODE WS2812FX_MODE
#include "ws2812fx_modes.def"
#undef WS2812FX_FIRST_MODE
#undef WS2812FX_MODE
    MODE_COUNT
};

#ifdef __cplusplus
extern "C"
{
#endif

    /* Immutable UTF-8 JSON object {"names":[...],"dimensions":[...]} indexed by mode ID.
     * Size excludes the final NUL.
     * Pointer remains valid for the lifetime of the program. No allocation or lock.
     * english == false selects Russian; size may be NULL. */
    const char *ws2812fx_get_modes_json(bool english, size_t *size);

#ifdef __cplusplus
}
#endif

#endif
