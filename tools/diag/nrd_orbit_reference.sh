#!/usr/bin/env bash
# Stage 7, section 3: large statistical reference for the nrd_orbit configuration (NRD at native
# resolution, camera orbit 0.5 rad over 40 frames, Custom preset, ReSTIR GI, fixed frame time
# 16.667 ms, frame-index seeds, synchronous pipeline compilation). RUNS independent renders per
# binary, interleaved (run r of every binary before run r+1) so that drift of GPU temperature or
# load affects all binaries alike. The last LAST frames of every render are kept for temporal
# statistics. Analysis: tools/diag/nrd_orbit_stats.py. Earlier reference sets are not touched;
# an existing output directory is resumed (renders already done are skipped).
# Usage: tools/diag/nrd_orbit_reference.sh <out dir> <runs> label=binary [label=binary ...]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; RUNS="$2"; shift 2
LAST="${LAST:-8}"
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
mkdir -p "$OUT"
R="$OUT/results.tsv"
[[ -f "$R" ]] || printf "label\trun\trc\tsha256\tseconds\tgpu_temp\n" > "$R"
{ nvidia-smi --query-gpu=name,driver_version --format=csv,noheader; uname -r; } > "$OUT/environment.txt"
for spec in "$@"; do echo "${spec%%=*}: $(sha256sum "${spec#*=}")"; done > "$OUT/binaries.txt"
for r in $(seq 1 "$RUNS"); do
  for spec in "$@"; do
    label="${spec%%=*}"; bin="${spec#*=}"
    awk -F'\t' -v l="$label" -v r="$r" '$1==l && $2==r {f=1} END{exit !f}' "$R" && continue
    w="$OUT/$label/run$r"; mkdir -p "$w/rtx-remix/logs" "$w/rtx-remix/captures"
    cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$w/rtx-remix/captures/" 2>/dev/null
    printf "%s\n" "rtx.graphicsPreset = 4" "rtx.dlssPreset = 2" "rtx.upscalerType = 0" > "$w/rtx.conf"
    temp=$(nvidia-smi --query-gpu=temperature.gpu --format=csv,noheader 2>/dev/null)
    t0=$SECONDS; rc=0
    (cd "$w" && env RTX_ENABLE_ASYNC_COMPILATION=0 RTX_INTEGRATE_INDIRECT_MODE=1 RTX_FRAME_TIME_DELTA_MS=16.667 \
       OFFSCREEN_CAMERA_ORBIT=0.5 OFFSCREEN_SAVE_LAST="$LAST" LD_LIBRARY_PATH="$PYPLUG:$USDLIB" \
       timeout 300 "$bin" 640 360 40 "$w/out.png" domyslna domyslne > "$w/stdout.log" 2>&1) || rc=$?
    cp -p "$w/rtx-remix/logs/remix-dxvk.log" "$w/dxvk.log" 2>/dev/null; rm -rf "${w:?}/rtx-remix"; rm -f "${w:?}"/*.dxvk-cache
    sha="-"; [[ -s "$w/out.png" ]] && sha=$(sha256sum "$w/out.png" | awk '{print $1}')
    printf "%s\t%s\t%s\t%s\t%s\t%s\n" "$label" "$r" "$rc" "$sha" "$((SECONDS - t0))" "$temp" >> "$R"
  done
  (( r % 10 == 0 )) && echo "$(date +%T) run $r"
done
awk -F'\t' 'NR>1 {n[$1]++; if ($3!=0) f[$1]++} END {for (k in n) printf "%s: %d renders, %d failed\n", k, n[k], f[k]+0}' "$R"
