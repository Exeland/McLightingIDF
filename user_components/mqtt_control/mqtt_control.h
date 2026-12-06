/*
 * @FilePath: mqtt_control.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-04
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#pragma once

#include <stddef.h>
#include "../../main/led_animator.h"

#define MQTT_CONTROL_MAX 384

/* ---- Custom profile: full control JSON (internal contract) ---- */

bool mqtt_control_parse(const char *data, size_t length, led_control_t *control);
size_t mqtt_control_format(const led_control_t *control, char *out, size_t capacity);

/* ---- Rocket Home generic-driver contract (experimental, MQTT 3.1.1 over
 * TCP). Converts between the cloud JSON commands and the common
 * led_control_t model. Parsing is strict: unknown fields, duplicate keys,
 * wrong types, out-of-range values, partial RGB objects, unknown programs
 * and trailing data are rejected without side effects. ---- */

#define ROCKET_PROGRAM_COUNT 10
#define ROCKET_WORK_SPEED_COUNT 6

/* Parses a /set payload: a JSON object with any subset of
 * {"state":"ON"|"OFF","brightness":0..100,"color":{"r","g","b"},
 * "program":"one".."ten","work_speed":"min".."turbo"}. Brightness is
 * converted to the internal 0..255 scale, programs to WS2812FX mode
 * identifiers, speed levels to the internal 0..255 scale. An empty object
 * is rejected. */
bool mqtt_rocket_parse(const char *data, size_t length, led_control_t *control);

/* Formats the applied snapshot. Effects outside the program table omit the
 * "program" field; the remaining parameters are always published. The speed
 * is published as the nearest cloud level without changing the animator. */
size_t mqtt_rocket_format(const led_control_t *control, char *out, size_t capacity);

/* A /get request is either an empty payload or an empty JSON object with
 * optional JSON whitespace between the braces. */
bool mqtt_rocket_get_request(const char *data, size_t length);

const char *mqtt_rocket_program_name(int index);    /* NULL outside 0..9 */
int mqtt_rocket_program_mode(int index);            /* -1 outside 0..9 */
int mqtt_rocket_mode_for_program(const char *name); /* -1 for unknown names */
const char *mqtt_rocket_program_for_mode(int mode); /* NULL outside the table */

const char *mqtt_rocket_work_speed_name(int index);      /* NULL outside 0..5 */
int mqtt_rocket_work_speed_value(int index);             /* -1 outside 0..5 */
int mqtt_rocket_work_speed_for_speed(int speed);         /* nearest level, -1 outside 0..255 */
int mqtt_rocket_speed_for_work_speed(const char *name);  /* -1 for unknown names */

int mqtt_rocket_brightness_from_percent(int percent);  /* -1 outside 0..100 */
int mqtt_rocket_brightness_to_percent(int brightness); /* -1 outside 0..255 */
