#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
sdk=${IDF_PATH:-../esp8266/ESP8266_RTOS_SDK}
out=${LED_MAP_HTTP_TEST_OUT:-.scratch/led-map-http-host}
mkdir -p "$out"
read -r -a extra <<< "${LED_MAP_TEST_CFLAGS:-}"
flags=(-g -Wall -Wextra -Werror "${extra[@]}" -Itests/led_map_http -Itests/led_map -Itests/led_map_spatial
       -Iuser_components/led_map -Iuser_components/ws2812 -Iuser_components/app_storage
       "-I$sdk/components/esp_common/include")
"${CC:-cc}" -std=c11 "${flags[@]}" -Dmalloc=transport_malloc -Dfree=transport_free \
    -c user_components/http_app/http_led_map.c -o "$out/http_led_map.o"
"${CC:-cc}" -std=c11 "${flags[@]}" tests/led_map_http/test_http.c \
    user_components/led_map/led_map.c "$out/http_led_map.o" -o "$out/http.exe"
# Compile the production auth callback and status handler with the Animator fixture.
awk '
  /^#define HTTP_SESSION_MS / { print; next }
  /^(static (uint32_t|void|bool) http_session_(owner|reset_timer|refresh|touch)|void logout_timer_ap_cb|bool http_led_map_authorized|static esp_err_t http_control_get)\(/ && !/;$/ { copy = 1 }
  copy { print }
  /^}/ { copy = 0 }
' user_components/http_app/http_app.c > "$out/http_session.inc"
"${CXX:-c++}" -std=c++11 "${flags[@]}" -I"$out" tests/led_map_http/test_animator.cpp main/animator_modulation.cpp \
    -o "$out/animator.exe"
"$out/http.exe"
"$out/animator.exe"
