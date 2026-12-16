#!/usr/bin/env bash
# Quick NRC render for iteration: tools/tests/nrc_quick_render.sh <out dir> <name> <frames> [rtx.conf lines...]
# Env: MODE (integrate indirect mode), OFFSCREEN_BIN, CAMERA (domyslna|alternatywna), LIGHT (domyslne|alternatywne), WIDTH, HEIGHT.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; NAME="$2"; FRAMES="$3"; shift 3
MODE="${MODE:-2}"
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
work="$OUT/work-$NAME"
mkdir -p "$work/rtx-remix/logs" "$work/rtx-remix/captures"
cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$work/rtx-remix/captures/" 2>/dev/null || true
: > "$work/rtx.conf"
for opt in "$@"; do echo "$opt" >> "$work/rtx.conf"; done
cd "$work"
RTX_ENABLE_ASYNC_COMPILATION=0 RTX_INTEGRATE_INDIRECT_MODE="$MODE" \
LD_LIBRARY_PATH="$PYPLUG:$USDLIB" \
  "${OFFSCREEN_BIN:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}" "${WIDTH:-1280}" "${HEIGHT:-720}" "$FRAMES" "$OUT/$NAME.png" "${CAMERA:-domyslna}" "${LIGHT:-domyslne}" > "$OUT/$NAME.log" 2>&1
cp -p rtx-remix/logs/remix-dxvk.log "$OUT/$NAME.dxvk.log" 2>/dev/null || true
grep -h "BENCHMARK_JSON" "$OUT/$NAME.log" | sed 's/.*"median_ms":\([0-9.]*\).*/median_ms \1/'
