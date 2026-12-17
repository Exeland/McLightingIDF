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
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "../WS2812FX-idf/ws2812fx_modes.h"
#include "mqtt_json.h"
#include "modulation_json.h"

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
    int program;
    int work_speed;
    bool http, direct;
    int stream, mask;
    char token[33];
    int realtime, session, sequence;
    modulation_command_t mod;
} scan_context_t;

typedef bool (*scan_value_t)(const char **cursor, scan_context_t *ctx);

static bool scan_state(const char **cursor, scan_context_t *ctx)
{
    return json_onoff(cursor, &ctx->control->on);
}

static bool scan_num_brightness(const char **cursor, scan_context_t *ctx)
{
    int value;
    if (!json_num(cursor, ctx->http ? 255 : 100, &value))
        return false;
    ctx->control->brightness = ctx->http ? value : mqtt_rocket_brightness_from_percent(value);
    return true;
}

static bool scan_num_speed(const char **cursor, scan_context_t *ctx)
{
    return json_num(cursor, 255, &ctx->control->speed);
}

static bool scan_color(const char **cursor, scan_context_t *ctx)
{
    return json_rgb(cursor, &ctx->control->color);
}

static bool scan_realtime(const char **cursor, scan_context_t *ctx)
{
    json_ws(cursor);
    if (strncmp(*cursor, "true", 4) == 0) {
        *cursor += 4;
        ctx->realtime = 1;
    } else if (strncmp(*cursor, "false", 5) == 0) {
        *cursor += 5;
        ctx->realtime = 0;
    } else {
        return false;
    }
    return true;
}

static bool scan_session(const char **cursor, scan_context_t *ctx)
{
    return json_num(cursor, INT_MAX, &ctx->session) && ctx->session > 0;
}

static bool scan_sequence(const char **cursor, scan_context_t *ctx)
{
    return json_num(cursor, INT_MAX, &ctx->sequence) && ctx->sequence > 0;
}

static bool scan_mod(const char **cursor, scan_context_t *ctx)
{
    return mod_parse(cursor, &ctx->mod);
}

static bool scan_keepalive(const char **cursor, scan_context_t *ctx)
{
    (void)ctx;
    return mod_true(cursor);
}

static bool scan_transport(const char **cursor, scan_context_t *ctx)
{
    char value[7];
    if (!json_name(cursor, value, sizeof(value))) return false;
    ctx->direct = strcmp(value, "direct") == 0;
    return ctx->direct || strcmp(value, "udp") == 0;
}

static bool scan_stream(const char **cursor, scan_context_t *ctx)
{
    return json_num(cursor, INT_MAX, &ctx->stream) && ctx->stream > 0;
}

static bool scan_mask(const char **cursor, scan_context_t *ctx)
{
    return json_num(cursor, DIRECT_ALL, &ctx->mask) && ctx->mask > 0;
}

static bool scan_udp_version(const char **cursor, scan_context_t *ctx)
{
    int version;
    (void)ctx;
    return json_num(cursor, LED_UDP_VERSION, &version) && version == LED_UDP_VERSION;
}

static bool scan_token(const char **cursor, scan_context_t *ctx)
{
    return json_name(cursor, ctx->token, sizeof(ctx->token)) &&
        strlen(ctx->token) == 32 &&
        strspn(ctx->token, "0123456789abcdef") == 32;
}

static bool scan_effect_id(const char **cursor, scan_context_t *ctx)
{
    return json_num(cursor, MODE_COUNT - 1, &ctx->control->mode);
}

static bool scan_effect(const char **cursor, scan_context_t *ctx)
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

static bool scan_program(const char **cursor, scan_context_t *ctx)
{
    char value[12];
    return ctx->program < 0 && json_name(cursor, value, sizeof(value)) &&
           (ctx->program = mqtt_rocket_mode_for_program(value)) >= 0;
}

static bool scan_work_speed(const char **cursor, scan_context_t *ctx)
{
    char value[12];
    return ctx->work_speed < 0 && json_name(cursor, value, sizeof(value)) &&
           (ctx->work_speed = mqtt_rocket_speed_for_work_speed(value)) >= 0;
}

static bool merge_alias(int alias, unsigned field, unsigned *fields, int *value)
{
    if (alias < 0)
        return true;
    if ((*fields & field) && *value != alias)
        return false;
    *value = alias;
    *fields |= field;
    return true;
}

/* Key dispatch table, shell-style: `for` over the rows replaces the key
 * if-chain, the row scanner parses the value. */
enum {
    HTTP_REALTIME = 1u << 5, HTTP_SESSION = 1u << 6, HTTP_SEQUENCE = 1u << 7,
    HTTP_MOD = 1u << 8, HTTP_KEEPALIVE = 1u << 9, HTTP_TRANSPORT = 1u << 10,
    UDP_VERSION = 1u << 11, UDP_TOKEN = 1u << 12, UDP_STREAM = 1u << 13, HTTP_MASK = 1u << 14
};
static const struct
{
    const char *key;
    unsigned field;
    scan_value_t scan;
} command_keys[] = {
    {"state", LED_CONTROL_POWER, scan_state},
    {"brightness", LED_CONTROL_BRIGHTNESS, scan_num_brightness},
    {"speed", LED_CONTROL_SPEED, scan_num_speed},
    {"color", LED_CONTROL_COLOR, scan_color},
    {"effect_id", LED_CONTROL_MODE, scan_effect_id},
    {"effect", 0, scan_effect},
    {"program", 0, scan_program},
    {"work_speed", 0, scan_work_speed},
    {"realtime", HTTP_REALTIME, scan_realtime},
    {"session", HTTP_SESSION, scan_session},
    {"sequence", HTTP_SEQUENCE, scan_sequence},
    {"mod", HTTP_MOD, scan_mod},
    {"keepalive", HTTP_KEEPALIVE, scan_keepalive},
    {"transport", HTTP_TRANSPORT, scan_transport},
    {"version", UDP_VERSION, scan_udp_version},
    {"token", UDP_TOKEN, scan_token},
    {"stream", UDP_STREAM, scan_stream},
    {"mask", HTTP_MASK, scan_mask},
};

static bool parse_control(const char *data, size_t length, bool http, bool udp, http_control_command_t *out)
{
    if (!data || !out || !length || length > (udp ? LED_UDP_MAX : MQTT_CONTROL_MAX) || memchr(data, 0, length))
        return false;
    char input[length + 1];
    memcpy(input, data, length);
    input[length] = 0;
    const char *cursor = input;
    led_control_t control = {0};
    scan_context_t ctx = {.control = &control, .named = -1, .program = -1,
                          .work_speed = -1, .http = http, .realtime = -1};
    if (!json_take(&cursor, '{'))
        return false;
    do
    {
        char key[20];
        size_t row;
        if (!json_name(&cursor, key, sizeof(key)) || !json_take(&cursor, ':'))
            return false;
        for (row = 0; row < sizeof(command_keys) / sizeof(command_keys[0]); ++row)
            if (strcmp(command_keys[row].key, key) == 0)
                break;
        if (row == sizeof(command_keys) / sizeof(command_keys[0]) ||
            (!http && command_keys[row].field >= HTTP_REALTIME) ||
            !command_keys[row].scan(&cursor, &ctx) ||
            (control.fields & command_keys[row].field))
            return false;
        control.fields |= command_keys[row].field;
    } while (json_take(&cursor, ','));
    if (!json_take(&cursor, '}'))
        return false;
    json_ws(&cursor);
    if (*cursor ||
        !merge_alias(ctx.named, LED_CONTROL_MODE, &control.fields, &control.mode) ||
        !merge_alias(ctx.program, LED_CONTROL_MODE, &control.fields, &control.mode) ||
        !merge_alias(ctx.work_speed, LED_CONTROL_SPEED, &control.fields, &control.speed))
        return false;
    const bool udp_transport = (control.fields & HTTP_TRANSPORT) != 0;
    if (udp) {
        const unsigned required = HTTP_SESSION | HTTP_SEQUENCE | UDP_VERSION | UDP_TOKEN;
        if (control.fields != (required | HTTP_KEEPALIVE) &&
            (control.fields != (required | HTTP_MOD) || ctx.mod.op != MOD_UPSERT ||
             ctx.mod.spec.type != MOD_PULSE))
            return false;
        control.fields = 0;
    } else if (http) {
        const unsigned fields = control.fields;
        const unsigned open = HTTP_REALTIME | HTTP_TRANSPORT;
        const unsigned opening = ctx.direct ? fields & ~HTTP_MASK : fields;
        if (udp_transport && (ctx.realtime != 1 ||
            (opening != open && (!ctx.direct || opening != (open | UDP_STREAM | UDP_TOKEN)))))
            return false;
        const unsigned update = HTTP_REALTIME | HTTP_SESSION | HTTP_SEQUENCE;
        const unsigned payload = LED_REALTIME_FIELDS | HTTP_MOD;
        if (ctx.realtime < 0 ? fields != LED_CONTROL_POWER :
            ctx.realtime == 0 ? fields != (HTTP_REALTIME | HTTP_SESSION) :
            !udp_transport && fields != HTTP_REALTIME && fields != (update | HTTP_KEEPALIVE) &&
            ((fields & update) != update || !(fields & payload) || (fields & ~(update | payload))))
            return false;
        control.fields &= LED_CONTROL_POWER | LED_REALTIME_FIELDS;
    }
    *out = (http_control_command_t){.control = control, .realtime = ctx.realtime,
        .session = ctx.session, .sequence = ctx.sequence, .mod = ctx.mod,
        .udp_transport = udp_transport, .direct = ctx.direct, .stream = ctx.stream,
        .mask = ctx.direct ? (ctx.mask ? ctx.mask : DIRECT_ALL) : 0};
    memcpy(out->token, ctx.token, sizeof(out->token));
    return true;
}

bool mqtt_control_parse(const char *data, size_t length, led_control_t *out)
{
    http_control_command_t command;
    if (!out || !parse_control(data, length, false, false, &command))
        return false;
    *out = command.control;
    return true;
}

bool http_control_parse(const char *data, size_t length, http_control_command_t *out)
{
    return parse_control(data, length, true, false, out);
}

bool udp_control_parse(const char *data, size_t length, http_control_command_t *out)
{
    return parse_control(data, length, true, true, out);
}

size_t mqtt_control_format(const led_control_t *c, char *out, size_t cap)
{
    if (!c || !out || !cap || c->mode < 0 || c->mode >= MODE_COUNT || !effects[c->mode])
        return 0;
    const char *state = c->on ? "ON" : "OFF";
    int percent = mqtt_rocket_brightness_to_percent(c->brightness);
    if (percent < 0)
        return 0;
    int length = snprintf(out, cap, "{\"state\":\"%s\",\"brightness\":%d,\"speed\":%d,"
                                    "\"color\":{\"r\":%d,\"g\":%d,\"b\":%d},\"effect\":\"%s\",\"effect_id\":%d}",
                          state, percent, c->speed, (c->color >> 16) & 255, (c->color >> 8) & 255, c->color & 255, effects[c->mode], c->mode);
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
