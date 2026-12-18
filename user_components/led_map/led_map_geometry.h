/*
 * @FilePath: led_map_geometry.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-18
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#ifndef LED_MAP_GEOMETRY_H
#define LED_MAP_GEOMETRY_H

#include <stdint.h>

/* A positive physical count determines a nonzero row width. */
static inline uint16_t led_map_snake_width(uint16_t count)
{
    return count < 16 ? count : 16;
}

static inline uint16_t led_map_snake_height(uint16_t count, uint16_t width)
{
    return (count + width - 1) / width;
}

static inline void led_map_snake_xy(uint16_t index, uint16_t width, uint8_t *x, uint8_t *y)
{
    const uint16_t row = index / width;
    const uint16_t column = index % width;
    *x = row & 1U ? width - 1U - column : column;
    *y = row;
}

#endif
