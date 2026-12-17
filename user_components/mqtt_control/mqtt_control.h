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

/* Both profiles use this /set parser. Brightness is an integer percentage.
 * Aliases for the same setting must agree when combined. */
bool mqtt_control_parse(const char *data, size_t length, led_control_t *control);
typedef struct {
    led_control_t control;
    int realtime; /* -1 for the legacy control dialect. */
    int session, sequence;
    modulation_command_t mod;
    bool udp_transport, direct;
    int stream;
    unsigned mask;
    char token[33];
} http_control_command_t;
bool http_control_parse(const char *data, size_t length, http_control_command_t *out);
bool udp_control_parse(const char *data, size_t length, http_control_command_t *out);
size_t mqtt_control_format(const led_control_t *control, char *out, size_t capacity);

#define ROCKET_PROGRAM_COUNT 10
#define ROCKET_WORK_SPEED_COUNT 6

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
