/*
 * @FilePath: mqtt_control.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-04
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#include "mqtt_control.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "../WS2812FX-idf/ws2812fx_modes.h"
#include "mqtt_json.h"

static const char *const effects[MODE_COUNT] = {
#define WS2812FX_MODE(id, name, handler, en, ru) [id] = #name,
#define WS2812FX_FIRST_MODE WS2812FX_MODE
#include "../WS2812FX-idf/ws2812fx_modes.def"
#undef WS2812FX_FIRST_MODE
#undef WS2812FX_MODE
};

/* Key/value scanners, one per table row: parse the value after ':' and
 * store it into the control block. `named` carries the machine identifier
 * seen via "effect", pairing it with "effect_id". */
typedef struct
{
    led_control_t *control;
    int named;
} custom_scan_ctx_t;

typedef bool (*custom_scan_t)(const char **cursor, custom_scan_ctx_t *ctx);

static bool scan_state(const char **cursor, custom_scan_ctx_t *ctx)
{
    return json_onoff(cursor, &ctx->control->on);
}

static bool scan_num_brightness(const char **cursor, custom_scan_ctx_t *ctx)
{
    return json_num(cursor, 255, &ctx->control->brightness);
}

static bool scan_num_speed(const char **cursor, custom_scan_ctx_t *ctx)
{
    return json_num(cursor, 255, &ctx->control->speed);
}

static bool scan_color(const char **cursor, custom_scan_ctx_t *ctx)
{
    return json_rgb(cursor, &ctx->control->color);
}

static bool scan_effect_id(const char **cursor, custom_scan_ctx_t *ctx)
{
    return json_num(cursor, MODE_COUNT - 1, &ctx->control->mode);
}

static bool scan_effect(const char **cursor, custom_scan_ctx_t *ctx)
{
    char value[64];
    if (ctx->named >= 0 || !json_name(cursor, value, sizeof(value)))
        return false;
    for (int i = 0; i < MODE_COUNT; ++i)
        if (effects[i] && strcmp(value, effects[i]) == 0)
        {
            ctx->named = i;
            return true;
        }
    return false;
}

/* Key dispatch table, shell-style: `for` over the rows replaces the key
 * if-chain, the row scanner parses the value. */
static const struct
{
    const char *key;
    unsigned field;
    custom_scan_t scan;
} custom_keys[] = {
    {"state", LED_CONTROL_POWER, scan_state},
    {"brightness", LED_CONTROL_BRIGHTNESS, scan_num_brightness},
    {"speed", LED_CONTROL_SPEED, scan_num_speed},
    {"color", LED_CONTROL_COLOR, scan_color},
    {"effect_id", LED_CONTROL_MODE, scan_effect_id},
    {"effect", 0, scan_effect},
};

bool mqtt_control_parse(const char *data, size_t length, led_control_t *out)
{
    if (!data || !out || !length || length > MQTT_CONTROL_MAX || memchr(data, 0, length))
        return false;
    char input[MQTT_CONTROL_MAX + 1];
    memcpy(input, data, length);
    input[length] = 0;
    const char *cursor = input;
    led_control_t control = {0};
    custom_scan_ctx_t ctx = {&control, -1};
    if (!json_take(&cursor, '{'))
        return false;
    do
    {
        char key[20];
        size_t row;
        if (!json_name(&cursor, key, sizeof(key)) || !json_take(&cursor, ':'))
            return false;
        for (row = 0; row < sizeof(custom_keys) / sizeof(custom_keys[0]); ++row)
            if (strcmp(custom_keys[row].key, key) == 0)
                break;
        if (row == sizeof(custom_keys) / sizeof(custom_keys[0]) ||
            !custom_keys[row].scan(&cursor, &ctx) ||
            (control.fields & custom_keys[row].field))
            return false;
        control.fields |= custom_keys[row].field;
    } while (json_take(&cursor, ','));
    if (!json_take(&cursor, '}'))
        return false;
    json_ws(&cursor);
    if (*cursor)
        return false;
    if (ctx.named >= 0)
    {
        if ((control.fields & LED_CONTROL_MODE) && control.mode != ctx.named)
            return false;
        control.mode = ctx.named;
        control.fields |= LED_CONTROL_MODE;
    }
    *out = control;
    return true;
}

size_t mqtt_control_format(const led_control_t *c, char *out, size_t cap)
{
    if (!c || !out || !cap || c->mode < 0 || c->mode >= MODE_COUNT || !effects[c->mode])
        return 0;
    const char *state = c->on ? "ON" : "OFF";
    int length = snprintf(out, cap, "{\"state\":\"%s\",\"brightness\":%d,\"speed\":%d,"
                                    "\"color\":{\"r\":%d,\"g\":%d,\"b\":%d},\"effect\":\"%s\",\"effect_id\":%d}",
                          state, c->brightness, c->speed, (c->color >> 16) & 255, (c->color >> 8) & 255, c->color & 255, effects[c->mode], c->mode);
    return length > 0 && (size_t)length < cap ? (size_t)length : 0;
}

/* ---- Rocket Home dialect ---- */

/* Fixed first-stage mapping. The modes are referenced by their catalog
 * identifiers, so a renamed or removed effect breaks the build instead of
 * being silently replaced. */
static const struct
{
    const char *name;
    int mode;
} rocket_programs[ROCKET_PROGRAM_COUNT] = {
    {"one", FX_MODE_STATIC},         {"two", FX_MODE_BLINK},
    {"three", FX_MODE_BREATH},       {"four", FX_MODE_COLOR_WIPE},
    {"five", FX_MODE_RAINBOW},       {"six", FX_MODE_RAINBOW_CYCLE},
    {"seven", FX_MODE_THEATER_CHASE}, {"eight", FX_MODE_TWINKLE},
    {"nine", FX_MODE_FIREWORKS},     {"ten", FX_MODE_FIRE_FLICKER},
};

/* WS2812FX derives frame delays from (255 - speed): a larger internal value
 * animates faster, so the cloud levels map ascending from min to turbo. */
static const struct
{
    const char *name;
    int speed;
} rocket_work_speeds[ROCKET_WORK_SPEED_COUNT] = {
    {"min", 0},   {"slow", 51},  {"medium", 102},
    {"fast", 153}, {"max", 204}, {"turbo", 255},
};

const char *mqtt_rocket_program_name(int index)
{
    if (index < 0 || index >= ROCKET_PROGRAM_COUNT)
        return NULL;
    return rocket_programs[index].name;
}

int mqtt_rocket_program_mode(int index)
{
    if (index < 0 || index >= ROCKET_PROGRAM_COUNT)
        return -1;
    return rocket_programs[index].mode;
}

int mqtt_rocket_mode_for_program(const char *name)
{
    if (!name)
        return -1;
    for (int i = 0; i < ROCKET_PROGRAM_COUNT; ++i)
        if (strcmp(rocket_programs[i].name, name) == 0)
            return rocket_programs[i].mode;
    return -1;
}

const char *mqtt_rocket_program_for_mode(int mode)
{
    for (int i = 0; i < ROCKET_PROGRAM_COUNT; ++i)
        if (rocket_programs[i].mode == mode)
            return rocket_programs[i].name;
    return NULL;
}

const char *mqtt_rocket_work_speed_name(int index)
{
    if (index < 0 || index >= ROCKET_WORK_SPEED_COUNT)
        return NULL;
    return rocket_work_speeds[index].name;
}

int mqtt_rocket_work_speed_value(int index)
{
    if (index < 0 || index >= ROCKET_WORK_SPEED_COUNT)
        return -1;
    return rocket_work_speeds[index].speed;
}

int mqtt_rocket_work_speed_for_speed(int speed)
{
    if (speed < 0 || speed > 255)
        return -1;
    int best = 0;
    for (int i = 1; i < ROCKET_WORK_SPEED_COUNT; ++i)
        if (abs(rocket_work_speeds[i].speed - speed) <
            abs(rocket_work_speeds[best].speed - speed))
            best = i;
    return best;
}

int mqtt_rocket_speed_for_work_speed(const char *name)
{
    if (!name)
        return -1;
    for (int i = 0; i < ROCKET_WORK_SPEED_COUNT; ++i)
        if (strcmp(rocket_work_speeds[i].name, name) == 0)
            return rocket_work_speeds[i].speed;
    return -1;
}

int mqtt_rocket_brightness_from_percent(int percent)
{
    if (percent < 0 || percent > 100)
        return -1;
    return (percent * 255 + 50) / 100;
}

int mqtt_rocket_brightness_to_percent(int brightness)
{
    if (brightness < 0 || brightness > 255)
        return -1;
    return (brightness * 100 + 127) / 255;
}

/* Key/value scanners, one per table row: parse the value after ':' and
 * store it into the control block. Return false on any deviation. */
static bool rocket_scan_state(const char **cursor, led_control_t *control)
{
    return json_onoff(cursor, &control->on);
}

static bool rocket_scan_brightness(const char **cursor, led_control_t *control)
{
    int percent;
    return json_num(cursor, 100, &percent) &&
           (control->brightness = mqtt_rocket_brightness_from_percent(percent)) >= 0;
}

static bool rocket_scan_color(const char **cursor, led_control_t *control)
{
    return json_rgb(cursor, &control->color);
}

static bool rocket_scan_program(const char **cursor, led_control_t *control)
{
    char value[12];
    return json_name(cursor, value, sizeof(value)) &&
           (control->mode = mqtt_rocket_mode_for_program(value)) >= 0;
}

static bool rocket_scan_speed_level(const char **cursor, led_control_t *control)
{
    char value[12];
    return json_name(cursor, value, sizeof(value)) &&
           (control->speed = mqtt_rocket_speed_for_work_speed(value)) >= 0;
}

/* Key dispatch table, shell-style: `for` over the rows replaces the key
 * if-chain, the row scanner parses the value. */
typedef bool (*rocket_scan_t)(const char **cursor, led_control_t *control);
static const struct
{
    const char *key;
    unsigned field;
    rocket_scan_t scan;
} rocket_keys[] = {
    {"state", LED_CONTROL_POWER, rocket_scan_state},
    {"brightness", LED_CONTROL_BRIGHTNESS, rocket_scan_brightness},
    {"color", LED_CONTROL_COLOR, rocket_scan_color},
    {"program", LED_CONTROL_MODE, rocket_scan_program},
    {"work_speed", LED_CONTROL_SPEED, rocket_scan_speed_level},
};

bool mqtt_rocket_parse(const char *data, size_t length, led_control_t *out)
{
    if (!data || !out || !length || length > MQTT_CONTROL_MAX || memchr(data, 0, length))
        return false;
    char input[MQTT_CONTROL_MAX + 1];
    memcpy(input, data, length);
    input[length] = 0;
    const char *cursor = input;
    led_control_t control = {0};
    if (!json_take(&cursor, '{'))
        return false;
    do
    {
        char key[12];
        size_t row;
        if (!json_name(&cursor, key, sizeof(key)) || !json_take(&cursor, ':'))
            return false;
        for (row = 0; row < sizeof(rocket_keys) / sizeof(rocket_keys[0]); ++row)
            if (strcmp(rocket_keys[row].key, key) == 0)
                break;
        if (row == sizeof(rocket_keys) / sizeof(rocket_keys[0]) ||
            !rocket_keys[row].scan(&cursor, &control) ||
            (control.fields & rocket_keys[row].field))
            return false;
        control.fields |= rocket_keys[row].field;
    } while (json_take(&cursor, ','));
    if (!json_take(&cursor, '}') || !control.fields)
        return false;
    json_ws(&cursor);
    if (*cursor)
        return false;
    *out = control;
    return true;
}

size_t mqtt_rocket_format(const led_control_t *c, char *out, size_t cap)
{
    if (!c || !out || !cap || c->mode < 0 || c->mode >= MODE_COUNT)
        return 0;
    int percent = mqtt_rocket_brightness_to_percent(c->brightness);
    int work_speed = mqtt_rocket_work_speed_for_speed(c->speed);
    if (percent < 0 || work_speed < 0)
        return 0;
    const char *state = c->on ? "ON" : "OFF";
    static const char body[] = "{\"state\":\"%s\",\"brightness\":%d,"
                               "\"color\":{\"r\":%d,\"g\":%d,\"b\":%d}";
    int length = snprintf(out, cap, body, state, percent, (c->color >> 16) & 255,
                          (c->color >> 8) & 255, c->color & 255);
    if (length <= 0 || (size_t)length >= cap)
        return 0;
    const char *program = mqtt_rocket_program_for_mode(c->mode);
    if (program)
    {
        int tail = snprintf(out + length, cap - (size_t)length, ",\"program\":\"%s\"",
                            program);
        if (tail <= 0)
            return 0;
        length += tail;
        if ((size_t)length >= cap)
            return 0;
    }
    int tail = snprintf(out + length, cap - (size_t)length, ",\"work_speed\":\"%s\"}",
                        rocket_work_speeds[work_speed].name);
    if (tail <= 0)
        return 0;
    length += tail;
    if ((size_t)length >= cap)
        return 0;
    out[length] = 0;
    return (size_t)length;
}

/* Bounded JSON-whitespace skip for length-checked buffers (no terminator). */
static size_t ws_skip(const char *data, size_t index, size_t length)
{
    while (index < length)
    {
        const char c = data[index];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
            break;
        ++index;
    }
    return index;
}

bool mqtt_rocket_get_request(const char *data, size_t length)
{
    if (!data || length > MQTT_CONTROL_MAX || memchr(data, 0, length))
        return false;
    if (length == 0)
        return true;
    size_t index = ws_skip(data, 0, length);
    if (index >= length || data[index] != '{')
        return false;
    index = ws_skip(data, index + 1, length);
    if (index >= length || data[index] != '}')
        return false;
    return ws_skip(data, index + 1, length) == length;
}
