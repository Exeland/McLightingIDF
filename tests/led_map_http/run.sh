#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
sdk=${IDF_PATH:-../esp8266/ESP8266_RTOS_SDK}
out=${LED_MAP_HTTP_TEST_OUT:-.scratch/led-map-http-host}
mkdir -p "$out"
read -r -a extra <<< "${LED_MAP_TEST_CFLAGS:-}"
flags=(-g -Wall -Wextra -Werror "${extra[@]}" -Itests/led_map_http -Itests/led_map
       -Iuser_components/led_map -Iuser_components/ws2812 -Iuser_components/app_storage
       "-I$sdk/components/esp_common/include")
"${CC:-cc}" -std=c11 "${flags[@]}" -Dmalloc=transport_malloc -Dfree=transport_free \
    -c user_components/http_app/http_led_map.c -o "$out/http_led_map.o"
"${CC:-cc}" -std=c11 "${flags[@]}" tests/led_map_http/test_http.c \
    user_components/led_map/led_map.c "$out/http_led_map.o" -o "$out/http.exe"
"${CXX:-c++}" -std=c++11 "${flags[@]}" tests/led_map_http/test_animator.cpp \
    -o "$out/animator.exe"
"$out/http.exe"
"$out/animator.exe"
