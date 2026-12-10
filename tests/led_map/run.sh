#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/../.."
sdk=${IDF_PATH:-../esp8266/ESP8266_RTOS_SDK}
out=${LED_MAP_TEST_OUT:-.scratch/led-map-host}
mkdir -p "$out"
includes=(-Itests/led_map -Iuser_components/led_map -Iuser_components/ws2812
          -Iuser_components/app_storage -Iuser_components/settings "-I$sdk/components/esp_common/include"
          "-I$sdk/components/nvs_flash/include")
read -r -a extra <<< "${LED_MAP_TEST_CFLAGS:-}"
flags=(-std=c11 -g -Wall -Wextra -Werror -pthread "${extra[@]}")
"${CC:-cc}" "${flags[@]}" "${includes[@]}" -Dmalloc=map_test_malloc \
    -Dcalloc=map_test_calloc -Dfree=map_test_free -c user_components/led_map/led_map.c \
    -o "$out/led_map.o"
"${CC:-cc}" "${flags[@]}" "${includes[@]}" -Dmalloc=map_test_malloc -Dfree=map_test_free \
    -D'CONFIG_DEFAULT_AP_SSID="esp"' -D'CONFIG_DEFAULT_AP_PASSWORD="12345678"' \
    -c user_components/app_storage/app_storage.c -o "$out/app_storage.o"
"${CC:-cc}" "${flags[@]}" "${includes[@]}" \
    -D'CONFIG_DEFAULT_AP_SSID="esp"' -D'CONFIG_DEFAULT_AP_PASSWORD="12345678"' \
    -c user_components/settings/settings.c -o "$out/settings.o"
"${CC:-cc}" "${flags[@]}" "${includes[@]}" tests/led_map/test_led_map.c \
    "$out/led_map.o" "$out/app_storage.o" "$out/settings.o" -o "$out/test_led_map.exe"
printf '#include "led_map.h"\nesp_err_t (*init_map)(uint16_t) = led_map_init;\n' |
    "${CXX:-c++}" -std=c++11 -Wall -Werror "${includes[@]}" -x c++ -fsyntax-only -

for scenario in codec fresh missing-key sync-fail state-oom mutex-oom load-oom \
    open-error size-error read-error read-disappeared type-error wrong-type-hidden \
    bad-size legacy-map legacy-replace legacy-corrupt bad-header version-error storage settings-storage concurrent concurrent-init; do
    "$out/test_led_map.exe" "$scenario"
done
"$out/test_led_map.exe" persist-write "$out/map.bin"
"$out/test_led_map.exe" persist-read "$out/map.bin"
"$out/test_led_map.exe" auto-create "$out/auto.bin"
"$out/test_led_map.exe" auto-reload "$out/auto.bin"
"$out/test_led_map.exe" auto-corrupt "$out/auto.bin"
"$out/test_led_map.exe" auto-write-error "$out/auto.bin"
"$out/test_led_map.exe" auto-reload "$out/auto.bin"
cp "$out/auto.bin" "$out/auto-commit.bin"
"$out/test_led_map.exe" auto-commit-error "$out/auto-commit.bin"
"$out/test_led_map.exe" auto-reload-small "$out/auto-commit.bin"
"$out/test_led_map.exe" auto-resize "$out/auto.bin"
"$out/test_led_map.exe" auto-user "$out/auto.bin"
"$out/test_led_map.exe" auto-user-reboot "$out/auto.bin"
