#!/usr/bin/env bash
# Runs one offscreen configuration N times per variant and prints the number of distinct
# images per variant (determinism bisection by runtime options; stage 5 audit).
# Usage: tools/diag/bisect_options.sh <out> <binary> <runs> <frames> <mode> "<base conf lines|...>" \
#          name1 "extra conf|..." name2 "extra conf|..." ...
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; BIN="$2"; RUNS="$3"; FRAMES="$4"; MODE="$5"; BASE="$6"; shift 6
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
while [[ $# -ge 2 ]]; do
  name="$1"; extra="$2"; shift 2
  hashes=()
  for r in $(seq 1 "$RUNS"); do
    d="$OUT/$name/run$r"; mkdir -p "$d/rtx-remix/logs" "$d/rtx-remix/captures"
    cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$d/rtx-remix/captures/" 2>/dev/null
    IFS='|' read -ra lines <<< "$BASE|$extra"
    : > "$d/rtx.conf"; for l in "${lines[@]}"; do [[ -n "$l" ]] && echo "$l" >> "$d/rtx.conf"; done
    (cd "$d" && env RTX_ENABLE_ASYNC_COMPILATION=0 RTX_INTEGRATE_INDIRECT_MODE="$MODE" RTX_FRAME_TIME_DELTA_MS=16.667 \
       LD_LIBRARY_PATH="$PYPLUG:$USDLIB" timeout 120 "$BIN" 640 360 "$FRAMES" "$d/out.png" domyslna domyslne > "$d/stdout.log" 2>&1)
    cp -p "$d/rtx-remix/logs/remix-dxvk.log" "$d/dxvk.log" 2>/dev/null; rm -rf "$d/rtx-remix"
    hashes+=("$(sha256sum "$d/out.png" 2>/dev/null | cut -c1-8)")
  done
  printf "%-28s distinct=%s  %s\n" "$name" "$(printf '%s\n' "${hashes[@]}" | sort -u | wc -l)" "$(printf '%s\n' "${hashes[@]}" | sort | uniq -c | tr -s ' ' | tr '\n' ';')"
done
