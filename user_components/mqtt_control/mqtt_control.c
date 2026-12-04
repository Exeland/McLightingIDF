#include "mqtt_control.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "../WS2812FX-idf/ws2812fx_modes.h"

static const char *const effects[MODE_COUNT] = {
#define WS2812FX_MODE(id, name, handler, en, ru) [id] = #name,
#define WS2812FX_FIRST_MODE WS2812FX_MODE
#include "../WS2812FX-idf/ws2812fx_modes.def"
#undef WS2812FX_FIRST_MODE
#undef WS2812FX_MODE
};

static void whitespace(const char **cursor)
{
    while (**cursor && strchr(" \r\n\t", **cursor)) ++*cursor;
}

static bool consume(const char **cursor, char token)
{
    whitespace(cursor);
    if (**cursor != token) return false;
    ++*cursor;
    return true;
}

static bool identifier(const char **cursor, char *out, size_t capacity)
{
    if (!consume(cursor, '"')) return false;
    const char *start = *cursor;
    while (isalnum((unsigned char)**cursor) || **cursor == '_') ++*cursor;
    size_t length = (size_t)(*cursor - start);
    if (**cursor != '"' || !length || length >= capacity) return false;
    memcpy(out, start, length);
    out[length] = 0;
    ++*cursor;
    return true;
}

static bool integer(const char **cursor, int max, int *out)
{
    whitespace(cursor);
    if (!isdigit((unsigned char)**cursor)) return false;
    bool zero = **cursor == '0';
    int value = *(*cursor)++ - '0';
    while (isdigit((unsigned char)**cursor)) {
        value = value * 10 + *(*cursor)++ - '0';
        if (zero || value > max) return false;
    }
    *out = value;
    return value <= max;
}

static bool rgb(const char **cursor, int *color)
{
    unsigned seen = 0;
    *color = 0;
    if (!consume(cursor, '{')) return false;
    do {
        char key[2];
        int value;
        if (!identifier(cursor, key, sizeof(key)) || !consume(cursor, ':') ||
            !integer(cursor, 255, &value)) return false;
        const char *channels = "bgr";
        const char *channel = strchr(channels, key[0]);
        if (!channel) return false;
        unsigned index = (unsigned)(channel - channels);
        if (seen & (1u << index)) return false;
        seen |= 1u << index;
        *color |= value << (8u * index);
    } while (consume(cursor, ','));
    return seen == 7 && consume(cursor, '}');
}

bool mqtt_control_parse(const char *data, size_t length, led_control_t *out)
{
    if (!data || !out || !length || length > MQTT_CONTROL_MAX || memchr(data, 0, length)) return false;
    char input[MQTT_CONTROL_MAX + 1];
    memcpy(input, data, length);
    input[length] = 0;
    const char *cursor = input;
    led_control_t control = {0};
    int named = -1;
    if (!consume(&cursor, '{')) return false;
    do {
        char key[20];
        unsigned field;
        if (!identifier(&cursor, key, sizeof(key)) || !consume(&cursor, ':')) return false;
        if (strcmp(key, "state") == 0) {
            char value[4];
            if (!identifier(&cursor, value, sizeof(value)) ||
                (strcmp(value, "ON") && strcmp(value, "OFF"))) return false;
            control.on = strcmp(value, "ON") == 0;
            field = LED_CONTROL_POWER;
        } else if (strcmp(key, "brightness") == 0) {
            if (!integer(&cursor, 255, &control.brightness)) return false;
            field = LED_CONTROL_BRIGHTNESS;
        } else if (strcmp(key, "speed") == 0) {
            if (!integer(&cursor, 255, &control.speed)) return false;
            field = LED_CONTROL_SPEED;
        } else if (strcmp(key, "color") == 0) {
            if (!rgb(&cursor, &control.color)) return false;
            field = LED_CONTROL_COLOR;
        } else if (strcmp(key, "effect_id") == 0) {
            if (!integer(&cursor, MODE_COUNT - 1, &control.mode)) return false;
            field = LED_CONTROL_MODE;
        } else if (strcmp(key, "effect") == 0) {
            char value[64];
            if (named >= 0 || !identifier(&cursor, value, sizeof(value))) return false;
            for (int i = 0; i < MODE_COUNT; ++i)
                if (effects[i] && strcmp(value, effects[i]) == 0) { named = i; break; }
            if (named < 0) return false;
            field = 0;
        } else return false;
        if (control.fields & field) return false;
        control.fields |= field;
    } while (consume(&cursor, ','));
    if (!consume(&cursor, '}')) return false;
    whitespace(&cursor);
    if (*cursor) return false;
    if (named >= 0) {
        if ((control.fields & LED_CONTROL_MODE) && control.mode != named) return false;
        control.mode = named;
        control.fields |= LED_CONTROL_MODE;
    }
    *out = control;
    return true;
}

size_t mqtt_control_format(const led_control_t *c, bool rocket, char *out, size_t cap)
{
    if (!c || !out || !cap || c->mode < 0 || c->mode >= MODE_COUNT || !effects[c->mode]) return 0;
    const char *state = c->on ? "ON" : "OFF";
    int length = rocket ? snprintf(out, cap, "{\"state\":\"%s\"}", state) :
        snprintf(out, cap, "{\"state\":\"%s\",\"brightness\":%d,\"speed\":%d,"
                 "\"color\":{\"r\":%d,\"g\":%d,\"b\":%d},\"effect\":\"%s\",\"effect_id\":%d}",
                 state, c->brightness, c->speed, (c->color >> 16) & 255,
                 (c->color >> 8) & 255, c->color & 255, effects[c->mode], c->mode);
    return length > 0 && (size_t)length < cap ? (size_t)length : 0;
}
