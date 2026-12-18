#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
sdk=${IDF_PATH:-.scratch/memory-001a-fix/sdk}
out=${WS2812_UART_HOST_OUT:-.scratch/led-uart-reliability-002/host}
mkdir -p "$out"
inc=(-Itests/ws2812_uart "-I$sdk/components/esp_common/include")
for threshold in 64 96; do
    "${CC:-clang}" -std=c11 -Wall -Wextra -Werror -DLED_UART_FIRST_FAULT_DIAGNOSTICS \
        "-DWS2812_UART_TX_THRESHOLD=$threshold" "${inc[@]}" \
        tests/ws2812_uart/test_uart.c -o "$out/uart-$threshold.exe"
    "$out/uart-$threshold.exe"
done
"${CXX:-clang++}" -std=c++17 -Wall -Wextra -Werror \
    -Itests/led_map_http -Itests/led_map -Itests/led_map_spatial -Iuser_components/led_map -Iuser_components/ws2812 \
    -Iuser_components/app_storage "-I$sdk/components/esp_common/include" \
    tests/led_map_http/test_animator.cpp main/animator_modulation.cpp -o "$out/animator.exe"
"$out/animator.exe"
