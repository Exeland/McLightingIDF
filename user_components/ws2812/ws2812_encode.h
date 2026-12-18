/*
 * @FilePath: ws2812_encode.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-18
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#ifndef WS2812_ENCODE_H_INCLUDED
#define WS2812_ENCODE_H_INCLUDED
#include <stdint.h>

/* Two MSB-first WS2812 bits per inverted UART 6N1 symbol. */
static inline void ws2812_encode_byte(uint8_t b, uint8_t out[4])
{
    static const uint8_t lut[4] = {0x37, 0x27, 0x36, 0x26};
    out[0] = lut[b >> 6];
    out[1] = lut[(b >> 4) & 3U];
    out[2] = lut[(b >> 2) & 3U];
    out[3] = lut[b & 3U];
}
#endif
