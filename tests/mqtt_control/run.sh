#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
sdk=${IDF_PATH:?Set IDF_PATH to ESP8266 RTOS SDK v3.4}
out=${MQTT_HOST_OUT:-.scratch/mqtt-integration-001/host}
mkdir -p "$out"
flags=(-std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all
       -D_CRT_SECURE_NO_WARNINGS)
inc=(-Iuser_components/mqtt_control -Iuser_components/settings)
"${CC:-clang}" "${flags[@]}" "${inc[@]}" tests/mqtt_control/test_control.c \
  user_components/mqtt_control/mqtt_control.c -o "$out/control.exe"
"$out/control.exe"
"${CC:-clang}" "${flags[@]}" "${inc[@]}" tests/mqtt_control/test_rocket.c \
  user_components/mqtt_control/mqtt_control.c -o "$out/rocket.exe"
"$out/rocket.exe"
printf '#define CONFIG_MQTT_PROTOCOL_311 1\n' > "$out/sdkconfig.h"
printf '#pragma once\n#define ESP_LOGI(...) ((void)0)\n#define ESP_LOGW(...) ((void)0)\n#define ESP_LOGE(...) ((void)0)\n' > "$out/esp_log.h"
printf '#pragma once\n' > "$out/esp_event.h"
printf '#pragma once\n#include <stdint.h>\n#include "esp_err.h"\n#define ESP_MAC_WIFI_STA 0\nesp_err_t esp_read_mac(uint8_t *, int);\n' > "$out/esp_system.h"
printf '#include <stddef.h>\ntypedef void *TaskHandle_t;\nvoid vTaskDelete(void *);\nvoid vTaskSuspend(void *);\n' > "$out/task_extra.h"
"${CC:-clang}" "${flags[@]}" "${inc[@]}" -include "$out/task_extra.h" -I"$out" \
  -Itests/led_map_http -I"$sdk/components/esp_common/include" -I"$sdk/components/mqtt/esp-mqtt/include" \
  tests/mqtt_control/test_service.c user_components/mqtt_control/mqtt_control.c \
  -o "$out/service.exe"
"$out/service.exe"
"${CC:-clang}" "${flags[@]}" "${inc[@]}" -I"$sdk/components/esp_common/include" \
  -I"$sdk/components/nvs_flash/include" tests/mqtt_control/test_settings.c \
  user_components/settings/mqtt_settings.c -o "$out/settings.exe"
"$out/settings.exe"
