/*
 * @FilePath: mqtt_json.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-05
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#pragma once

#include <ctype.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Shared JSON token scanner for the custom and Rocket control parsers.
 * Every helper takes a cursor over a NUL-terminated buffer and advances it
 * only on success, keeping tokenization identical across the dialects. */

static inline void json_ws(const char **cursor)
{
    while (**cursor == ' ' || **cursor == '\r' || **cursor == '\n' || **cursor == '\t')
        ++*cursor;
}

static inline bool json_take(const char **cursor, char token)
{
    json_ws(cursor);
    if (**cursor != token)
        return false;
    ++*cursor;
    return true;
}

/* Quoted name of alphanumerics and underscores: at least one character and
 * strictly shorter than `cap`. */
static inline bool json_name(const char **cursor, char *out, size_t cap)
{
    if (!json_take(cursor, '"'))
        return false;
    const char *start = *cursor;
    while (isalnum((unsigned char)**cursor) || **cursor == '_')
        ++*cursor;
    const size_t length = (size_t)(*cursor - start);
    if (**cursor != '"' || !length || length >= cap)
        return false;
    memcpy(out, start, length);
    out[length] = '\0';
    ++*cursor;
    return true;
}

/* Strict JSON integer: no sign, no leading zeros, rejected beyond `max`. */
static inline bool json_num(const char **cursor, int max, int *out)
{
    json_ws(cursor);
    if (!isdigit((unsigned char)**cursor))
        return false;
    const bool zero = **cursor == '0';
    int value = *(*cursor)++ - '0';
    while (isdigit((unsigned char)**cursor))
    {
        const int digit = *(*cursor)++ - '0';
        if (zero || value > max / 10 || (value == max / 10 && digit > max % 10))
            return false;
        value = value * 10 + digit;
    }
    *out = value;
    return value <= max;
}

/* {"r":0..255,"g":..,"b":..} in any channel order, duplicates rejected. */
static inline bool json_rgb(const char **cursor, int *color)
{
    unsigned seen = 0;
    *color = 0;
    if (!json_take(cursor, '{'))
        return false;
    do
    {
        char key[2];
        int value;
        if (!json_name(cursor, key, sizeof(key)) || !json_take(cursor, ':') ||
            !json_num(cursor, 255, &value))
            return false;
        const char *channel = strchr("bgr", key[0]);
        if (!channel)
            return false;
        const unsigned index = (unsigned)(channel - "bgr");
        const unsigned bit = 1u << index;
        if (seen & bit)
            return false;
        *color |= value << (8u * index);
        seen |= bit;
    } while (json_take(cursor, ','));
    return seen == 7 && json_take(cursor, '}');
}

/* "ON" / "OFF". */
static inline bool json_onoff(const char **cursor, bool *on)
{
    char value[4];
    if (!json_name(cursor, value, sizeof(value)))
        return false;
    *on = strcmp(value, "ON") == 0;
    return *on || strcmp(value, "OFF") == 0;
}

#ifdef __cplusplus
}
#endif
