/*
 * @FilePath: direct_atag.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-18
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#pragma once

#include <stddef.h>
#include <string.h>
#include "../../main/led_animator.h"

enum
{
    DIRECT_ATAG_VERSION = 3,
    DIRECT_ATAG_HEADER = 24
};
typedef struct
{
    uint32_t sequence;
    uint8_t id[16];
    led_control_t snapshot;
} direct_atag_t;

/* The caller supplies one complete datagram. Output changes only on success. */
static inline bool direct_atag_parse(const uint8_t *data, size_t size, direct_atag_t *out)
{
    if (size < DIRECT_ATAG_HEADER || size > LED_UDP_MAX ||
        data[0] != 'M' || data[1] != 'L' || data[2] != DIRECT_ATAG_VERSION || data[3] != 0)
        return false;
    direct_atag_t packet;
    memset(&packet, 0, sizeof(packet));
    for (unsigned i = 0; i < 4; ++i)
        packet.sequence |= (uint32_t)data[4 + i] << (8 * i);
    if (!packet.sequence)
        return false;

    for (size_t pos = DIRECT_ATAG_HEADER; pos < size;)
    {
        if (size - pos < 2)
            return false;
        const unsigned tag = data[pos++];
        const unsigned length = data[pos++];
        if (length > size - pos)
            return false;
        const uint8_t *value = data + pos;
        unsigned field = 0;
        switch (tag)
        {
        case 0x01:
            if (length != 1)
                return false;
            field = LED_CONTROL_SPEED;
            packet.snapshot.speed = value[0];
            break;
        case 0x02:
            if (length != 1)
                return false;
            field = LED_CONTROL_BRIGHTNESS;
            packet.snapshot.brightness = value[0];
            break;
        case 0x03:
            if (length != 3)
                return false;
            field = LED_CONTROL_COLOR;
            packet.snapshot.color = ((int)value[0] << 16) | ((int)value[1] << 8) | value[2];
            break;
        default:
            if (!(tag & 0x80))
                return false;
            break;
        }
        if (packet.snapshot.fields & field)
            return false;
        packet.snapshot.fields |= field;
        pos += length;
    }
    if (size != DIRECT_ATAG_HEADER && !packet.snapshot.fields)
        return false;

    memcpy(packet.id, data + 8, sizeof(packet.id));
    *out = packet;
    return true;
}
