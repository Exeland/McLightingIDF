#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
sdk=${IDF_PATH:?Set IDF_PATH to a copy of ESP8266 SDK v3.4 with the project patch applied}
out=${MEMORY_FIX_TEST_OUT:-.scratch/memory-001a-fix/host}
mkdir -p "$out"
"${PYTHON:-python}" tests/memory_001a_fix/extract_httpd.py "$sdk" "$out"

flags=(-std=c11 -g -O1 -Wall -Wextra -Werror -fno-omit-frame-pointer
       -fsanitize=address,undefined -fno-sanitize-recover=all)
"${CC:-clang}" "${flags[@]}" -Iuser_components/dns_server tests/memory_001a_fix/test_dns.c \
  user_components/dns_server/dns_response.c -o "$out/test_dns.exe"
"${CC:-clang}" "${flags[@]}" "-I$out" tests/memory_001a_fix/test_httpd.c -o "$out/test_httpd.exe"
"$out/test_dns.exe"
"$out/test_httpd.exe"
