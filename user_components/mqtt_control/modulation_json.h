/*
 * @FilePath: modulation_json.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-16
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#pragma once

#include "../../main/animator_modulation.h"
#include "mqtt_json.h"

static bool mod_signed(const char **cursor, int16_t *value)
{
    const bool negative = json_take(cursor, '-');
    int magnitude;
    if ((negative && (**cursor < '0' || **cursor > '9')) || !json_num(cursor, 255, &magnitude))
        return false;
    *value = negative ? -magnitude : magnitude;
    return true;
}

static bool mod_value(const char **cursor, int16_t values[3], bool *rgb)
{
    *rgb = json_take(cursor, '{');
    if (!*rgb)
        return mod_signed(cursor, values);
    unsigned seen = 0;
    do
    {
        char key[2];
        if (!json_name(cursor, key, sizeof(key)) || !json_take(cursor, ':'))
            return false;
        const char *channels = "rgb";
        const char *channel = strchr(channels, key[0]);
        if (!channel)
            return false;
        const unsigned index = channel - channels;
        if ((seen & (1u << index)) || !mod_signed(cursor, &values[index]))
            return false;
        seen |= 1u << index;
    } while (json_take(cursor, ','));
    return seen == 7 && json_take(cursor, '}');
}

static bool mod_choice(const char **cursor, const char *const *choices, unsigned count, uint8_t *value)
{
    char name[16];
    if (!json_name(cursor, name, sizeof(name)))
        return false;
    for (unsigned index = 0; index < count; ++index)
    {
        if (strcmp(choices[index], name) == 0)
        {
            *value = index;
            return true;
        }
    }
    return false;
}

static bool mod_true(const char **cursor)
{
    json_ws(cursor);
    if (strncmp(*cursor, "true", 4) != 0)
        return false;
    *cursor += 4;
    return true;
}

static bool mod_parse(const char **cursor, modulation_command_t *command)
{
    enum
    {
        OP,
        SLOT,
        TARGET,
        MIX,
        TYPE,
        RESTART,
        VALUE,
        FROM,
        TO,
        PEAK,
        LOW,
        HIGH,
        DURATION,
        ATTACK,
        HOLD,
        RELEASE,
        PERIOD,
        PHASE,
        DUTY
    };
    static const char *const keys[] = {
        "op", "slot", "target", "mix", "type", "restart",
        "value", "from", "to", "peak", "low", "high",
        "duration_ms", "attack_ms", "hold_ms", "release_ms", "period_ms", "phase_permille", "duty_permille"};
    static const char *const ops[] = {"upsert", "remove"};
    static const char *const targets[] = {"speed", "brightness", "color"};
    static const char *const mixes[] = {"replace", "add"};
    static const char *const types[] = {"set", "ramp", "pulse", "sine", "square"};
    modulation_spec_t *spec = &command->spec;
    unsigned seen = 0, rgb_fields = 0;
    if (!json_take(cursor, '{'))
        return false;
    do
    {
        char key[20];
        unsigned field = 0;
        if (!json_name(cursor, key, sizeof(key)) || !json_take(cursor, ':'))
            return false;
        while (field < sizeof(keys) / sizeof(*keys) && strcmp(key, keys[field]) != 0)
            ++field;
        if (field == sizeof(keys) / sizeof(*keys) || (seen & (1u << field)))
            return false;
        seen |= 1u << field;
        int number;
        switch (field)
        {
        case OP:
            if (!mod_choice(cursor, ops, 2, &command->op))
                return false;
            command->op += MOD_UPSERT;
            break;
        case SLOT:
            if (!json_num(cursor, MOD_SLOT_COUNT - 1, &number))
                return false;
            command->slot = number;
            break;
        case TARGET:
            if (!mod_choice(cursor, targets, 3, &spec->target))
                return false;
            break;
        case MIX:
            if (!mod_choice(cursor, mixes, 2, &spec->mix))
                return false;
            break;
        case TYPE:
            if (!mod_choice(cursor, types, 5, &spec->type))
                return false;
            break;
        case RESTART:
            if (!mod_true(cursor))
                return false;
            command->restart = true;
            break;
        case VALUE:
        case FROM:
        case TO:
        case PEAK:
        case LOW:
        case HIGH:
        {
            bool rgb;
            const bool first = field == FROM || field == LOW;
            const unsigned aliases = first ? (1u << FROM) | (1u << LOW) : (1u << VALUE) | (1u << TO) | (1u << PEAK) | (1u << HIGH);
            if ((seen & aliases) != (1u << field) ||
                !mod_value(cursor, first ? spec->from : spec->to, &rgb))
                return false;
            if (rgb)
                rgb_fields |= 1u << field;
            break;
        }
        default:
            if (!json_num(cursor, field >= PHASE ? 999 : 60000, &number))
                return false;
            if (field == HOLD)
                spec->hold = number;
            else if (field == RELEASE)
                spec->release = number;
            else if (field == PHASE)
                spec->phase = number;
            else if (field == DUTY)
                spec->duty = number;
            else
                spec->duration = number;
            break;
        }
    } while (json_take(cursor, ','));
    if (!json_take(cursor, '}'))
        return false;

#define FIELD(name) (1u << (name))
    const unsigned address = FIELD(OP) | FIELD(SLOT);
    if (command->op == MOD_REMOVE)
        return seen == address;
    if (command->op != MOD_UPSERT)
        return false;

    const unsigned value_fields[] = {
        FIELD(VALUE), FIELD(FROM) | FIELD(TO), FIELD(FROM) | FIELD(PEAK),
        FIELD(LOW) | FIELD(HIGH), FIELD(LOW) | FIELD(HIGH)};
    const unsigned time_fields[] = {0, FIELD(DURATION), FIELD(ATTACK) | FIELD(HOLD) | FIELD(RELEASE),
                                    FIELD(PERIOD), FIELD(PERIOD)};
    const unsigned values = value_fields[spec->type];
    const unsigned required = address | FIELD(TARGET) | FIELD(MIX) | FIELD(TYPE) |
                              values | time_fields[spec->type];
    unsigned optional = FIELD(RESTART);
    if (spec->type >= MOD_SINE)
        optional |= FIELD(PHASE);
    if (spec->type == MOD_SQUARE)
        optional |= FIELD(DUTY);
    if ((seen & ~optional) != required || rgb_fields != (spec->target == MOD_COLOR ? values : 0))
        return false;
    if (spec->mix == MOD_REPLACE)
    {
        for (unsigned index = 0; index < 3; ++index)
            if (spec->from[index] < 0 || spec->to[index] < 0)
                return false;
    }
    if (spec->type == MOD_SET)
        return true;
    if (spec->duration < MOD_SAMPLE_MS)
        return false;
    if (spec->type == MOD_PULSE &&
        (spec->release < MOD_SAMPLE_MS || (unsigned)spec->duration + spec->hold + spec->release > 60000))
        return false;
    if (spec->type >= MOD_SINE && spec->duration < 120)
        return false;
    if (spec->type == MOD_SQUARE)
    {
        if (!(seen & FIELD(DUTY)))
            spec->duty = 500;
        if ((unsigned)spec->duration * spec->duty < MOD_SAMPLE_MS * 1000 ||
            (unsigned)spec->duration * (1000 - spec->duty) < MOD_SAMPLE_MS * 1000)
            return false;
    }
    return true;
#undef FIELD
}
