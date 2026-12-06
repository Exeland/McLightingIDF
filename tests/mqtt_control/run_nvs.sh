#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
sdk=${IDF_PATH:?Set IDF_PATH to ESP8266 RTOS SDK v3.4}
nvs="$sdk/components/nvs_flash"
host="$nvs/test_nvs_host"
out=${MQTT_NVS_OUT:-.scratch/mqtt-integration-001/nvs-host}
mkdir -p "$out/rom" "$out/freertos"
printf '#define WARN(...) ((void)0)\n' > "$out/catch.hpp"
printf '#pragma once\n#define ESP_LOGI(...) ((void)0)\n#define ESP_LOGW(...) ((void)0)\n#define ESP_LOGE(...) ((void)0)\n#define ESP_LOGD(...) ((void)0)\n' > "$out/esp_log.h"
printf '#pragma once\n#include <stdint.h>\ntypedef uint32_t TickType_t;\n#define portMAX_DELAY 0xFFFFFFFFu\n' > "$out/freertos/FreeRTOS.h"
printf '#pragma once\n' > "$out/freertos/portmacro.h"
printf '#pragma once\n#include <stdint.h>\n' > "$out/freertos/semphr.h"
printf '#pragma once\nvoid taskENTER_CRITICAL(void);\nvoid taskEXIT_CRITICAL(void);\n' > "$out/freertos/task.h"
printf '#pragma once\n#include <stdint.h>\n#include "esp_err.h"\n#define ESP_MAC_WIFI_STA 0\nesp_err_t esp_read_mac(uint8_t *, int);\n' > "$out/esp_system.h"
cp "$host/crc.h" "$out/rom/crc.h"
inc=(-I"$out" -I"$nvs/include" -I"$nvs/src" -I"$host" -I"$sdk/components/esp_common/include"
     -I"$sdk/components/spi_flash/include" -Iuser_components/settings -Iuser_components/app_storage)
flags=(-g -O1 -D__ESP_FILE__=__FILE__ -include stdlib.h -fsanitize=address,undefined
       -fno-sanitize-recover=all -ffunction-sections -fdata-sections
       -D'CONFIG_DEFAULT_AP_SSID="esp"' -D'CONFIG_DEFAULT_AP_PASSWORD="12345678"')
"${CC:-clang}" -std=c11 "${flags[@]}" "${inc[@]}" -c user_components/app_storage/app_storage.c -o "$out/app_storage.o"
"${CC:-clang}" -std=c11 "${flags[@]}" "${inc[@]}" -c user_components/settings/settings.c -o "$out/settings.o"
"${CC:-clang}" -std=c11 "${flags[@]}" "${inc[@]}" -c user_components/settings/mqtt_settings.c -o "$out/mqtt_settings.o"
"${CXX:-clang++}" -std=c++14 "${flags[@]}" "${inc[@]}" -Wl,--gc-sections tests/mqtt_control/test_nvs.cpp \
  "$out/app_storage.o" "$out/settings.o" "$out/mqtt_settings.o" \
  "$nvs/src/"{nvs_types,nvs_api,nvs_page,nvs_pagemanager,nvs_storage,nvs_item_hash_list}.cpp \
  "$host/"{spi_flash_emulation,crc,esp_error_check_stub}.cpp -o "$out/nvs.exe"
"$out/nvs.exe"
