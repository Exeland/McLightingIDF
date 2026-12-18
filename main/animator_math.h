/*
 * @FilePath: animator_math.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-18
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#ifndef MAIN_ANIMATOR_MATH_H_
#define MAIN_ANIMATOR_MATH_H_
#include <stdint.h>
#include <stdbool.h>

static inline uint8_t animator_scale_channel(uint8_t color, uint8_t brightness)
{
    return (uint8_t)(((uint16_t)color * brightness + 127U) / 255U);
}

static inline bool animator_color_order(const char *order, uint8_t out[3])
{
    if (!order || !out)
        return false;
    unsigned seen = 0;
    uint8_t indices[3];
    for (unsigned i = 0; i < 3; ++i)
    {
        unsigned channel;
        switch (order[i])
        {
        case 'R':
            channel = 0;
            break;
        case 'G':
            channel = 1;
            break;
        case 'B':
            channel = 2;
            break;
        default:
            return false;
        }
        if (seen & (1U << channel))
            return false;
        seen |= 1U << channel;
        indices[channel] = (uint8_t)i;
    }
    if (order[3] != '\0')
        return false;
    for (unsigned i = 0; i < 3; ++i)
        out[i] = indices[i];
    return true;
}
#endif
