#pragma once

#include <stddef.h>
#include "../../main/led_animator.h"

#define MQTT_CONTROL_MAX 384

bool mqtt_control_parse(const char *data, size_t length, led_control_t *control);
size_t mqtt_control_format(const led_control_t *control, bool rocket, char *out, size_t capacity);
