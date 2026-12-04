#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
sdk=${IDF_PATH:?Set IDF_PATH to ESP8266 RTOS SDK v3.4}
nvs="$sdk/components/nvs_flash"
host="$nvs/test_nvs_host"
out=.scratch/mqtt-integration-001/nvs-host
mkdir -p "$out/rom"
printf '#define WARN(...) ((void)0)\n' > "$out/catch.hpp"
cp "$host/crc.h" "$out/rom/crc.h"
inc=(-I"$out" -I"$nvs/include" -I"$nvs/src" -I"$host" -I"$sdk/components/esp_common/include"
     -I"$sdk/components/spi_flash/include" -Iuser_components/mqtt_control)
flags=(-g -O1 -D__ESP_FILE__=__FILE__ -include stdlib.h -fsanitize=address,undefined -fno-sanitize-recover=all)
"${CC:-clang}" -std=c11 "${flags[@]}" "${inc[@]}" -c user_components/mqtt_control/mqtt_settings.c -o "$out/settings.o"
"${CXX:-clang++}" -std=c++11 "${flags[@]}" "${inc[@]}" tests/mqtt_control/test_nvs.cpp "$out/settings.o" \
  "$nvs/src/"{nvs_types,nvs_api,nvs_page,nvs_pagemanager,nvs_storage,nvs_item_hash_list}.cpp \
  "$host/"{spi_flash_emulation,crc,esp_error_check_stub}.cpp -o "$out/nvs.exe"
"$out/nvs.exe"
