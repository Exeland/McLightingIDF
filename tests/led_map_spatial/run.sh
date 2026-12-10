#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
fx=${FX_SOURCE_DIR:-user_components/WS2812FX-idf}
out=${LED_SPATIAL_TEST_OUT:-.scratch/led-map-004b/host-fx}
mkdir -p "$out"
read -r -a extra <<< "${FX_TEST_CFLAGS:-}"
read -r -a sanitizers <<< "${FX_TEST_SANITIZERS--fsanitize=address,undefined -fno-sanitize-recover=all}"
"${CXX:-clang++}" -std=c++11 -O1 -g "${sanitizers[@]}" \
  -ffunction-sections -fdata-sections -Wl,--gc-sections,--wrap=malloc,--wrap=calloc,--wrap=realloc "${extra[@]}" \
  "-I$fx" -Itests/led_map_spatial -Itests/led_map_http \
  tests/led_map_spatial/test_effects.cpp \
  "$fx/"{FX,FX_fcn,colorpalettes,colorutils,hsv2rgb,lib8tion,noise}.cpp \
  -x c++ "$fx/ws2812fx_modes.c" -o "$out/effects.exe"
"$out/effects.exe"
