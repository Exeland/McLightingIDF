#!/usr/bin/env bash
# Build only. Run from the project root using the ESP8266 bundle's MSYS bash.
set -euo pipefail

tools=${ESP8266_TOOLS_DIR:-../esp8266}
sdk=${MC_LIGHTING_SDK:-$PWD/.local/esp8266-sdk-v3.4}
case "${1:-normal}" in
    normal) out="$PWD/build"; flags=() ;;
    diag)
        out="$PWD/build-diagnostics"
        timing="-DMEMORY_RESOURCE_DIAGNOSTICS -DFRAME_TIMING_DIAGNOSTICS -fstack-usage"
        flags=("EXTRA_CFLAGS=-DMQTT_RESOURCE_DIAGNOSTICS -DLED_UART_FIRST_FAULT_DIAGNOSTICS $timing"
               "EXTRA_CXXFLAGS=-DLED_UART_FIRST_FAULT_DIAGNOSTICS $timing")
        ;;
    *) printf 'Usage: %s [normal|diag]\n' "$0" >&2; exit 2 ;;
esac
out=${MC_LIGHTING_BUILD_DIR:-$out}
source "$tools/scripts/activate.sh"
sdk=$(cygpath -ua "$sdk")
out=$(cygpath -ua "$out")
mkdir -p "$out/.tmp"
export TMPDIR="$out/.tmp"
export TMP="$(cygpath -w "$TMPDIR")" TEMP="$(cygpath -w "$TMPDIR")"
export GIT_CONFIG_COUNT=2
export GIT_CONFIG_KEY_0=safe.directory GIT_CONFIG_VALUE_0="$(cygpath -m "$PWD")"
export GIT_CONFIG_KEY_1=safe.directory GIT_CONFIG_VALUE_1="$(cygpath -m "$sdk")"
exec make -j"${MC_LIGHTING_JOBS:-4}" all "IDF_PATH:=$sdk" "BUILD_DIR_BASE:=$out" "${flags[@]}"
