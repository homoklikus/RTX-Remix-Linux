#!/usr/bin/env bash
# Stage 6: NRD input copy on by default. Correctness and resource lifecycle under changes during
# one run: denoiser/upscaler backend, render resolution and scene (geometry, lights).
# Every case runs with and without the copy (RTX_NRD_COPY_INPUT=0), the switching cases also under
# the Vulkan validation layer. Checks: exit code, validation errors, "NRD ... input copy
# created/released" log lines (a copy per new resolution, released when NRD stops reading
# aliased inputs), final image saved.
# Usage: tools/diag/nrd_copy_lifecycle.sh <out> [binary]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; BIN="${2:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}"
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
mkdir -p "$OUT"; R="$OUT/results.tsv"
printf "case\tcopy\tvalidation\trc\tvalidation_errors\tcopies_created\tcopies_released\timage\n" > "$R"
sha256sum "$BIN" > "$OUT/binary.sha256"
P="rtx.graphicsPreset = 4|rtx.dlssPreset = 2"
# backend switches: NRD native -> DLSS-SR+NRD (other render size) -> TAA-U at 50 % -> DLSS-RR (NRD unused) -> NRD native
BACKEND="20:rtx.upscalerType=1,40:rtx.upscalerType=3,40:rtx.resolutionScale=0.5,60:rtx.upscalerType=1,60:rtx.enableRayReconstruction=True,80:rtx.enableRayReconstruction=False,80:rtx.upscalerType=0"
# resolution: TAA-U with changing scale
RESOLUTION="20:rtx.resolutionScale=0.5,40:rtx.resolutionScale=0.75,60:rtx.resolutionScale=0.33,80:rtx.resolutionScale=1.0"
declare -A CASES=(
  [backend]="$P|rtx.upscalerType = 0;$BACKEND;"
  [resolution]="$P|rtx.upscalerType = 3;$RESOLUTION;"
  [scene]="$P|rtx.upscalerType = 0;;OFFSCREEN_GEOMETRY_MOVE_FRAME=30 OFFSCREEN_LIGHT_SWITCH_FRAME=60"
  [interior]="$P|rtx.upscalerType = 0;;OFFSCREEN_SCENE=interior"
  [manylights_dlss]="$P|rtx.upscalerType = 1;;OFFSCREEN_SCENE=manylights"
)
for name in backend resolution scene interior manylights_dlss; do
  IFS=';' read -r conf switch extra <<< "${CASES[$name]}"
  for copy in 1 0; do for val in 0 1; do
    [[ "$val" == 1 && "$name" != backend && "$name" != resolution ]] && continue
    w="$OUT/$name-copy$copy-val$val"; mkdir -p "$w/rtx-remix/logs" "$w/rtx-remix/captures"
    cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$w/rtx-remix/captures/" 2>/dev/null
    IFS='|' read -ra lines <<< "$conf"; printf "%s\n" "${lines[@]}" > "$w/rtx.conf"
    envs=(RTX_ENABLE_ASYNC_COMPILATION=0 RTX_FRAME_TIME_DELTA_MS=16.667 RTX_NRD_COPY_INPUT="$copy"
          RTX_INTEGRATE_INDIRECT_MODE=1 LD_LIBRARY_PATH="$PYPLUG:$USDLIB")
    [[ -n "$switch" ]] && envs+=(OFFSCREEN_CONFIG_SWITCH="$switch")
    for e in $extra; do envs+=("$e"); done
    if [[ "$val" == 1 ]]; then
      envs+=(VK_LAYER_PATH="$ROOT/.data/vulkan-validation" DXVK_ENABLE_VALIDATION_LAYERS=1 DXVK_ENABLE_VALIDATION_LAYER_EXTENDED_VALIDATION=0)
    fi
    rc=0
    (cd "$w" && exec env "${envs[@]}" timeout 600 "$BIN" 640 360 100 "$w/out.png" domyslna domyslne > "$w/stdout.log" 2>&1) || rc=$?
    cp -p "$w/rtx-remix/logs/remix-dxvk.log" "$w/dxvk.log" 2>/dev/null
    rm -rf "${w:?}/rtx-remix"; rm -f "${w:?}"/*.dxvk-cache
    verr=$(grep -cE "Validation Error|VUID-" "$w/stdout.log" "$w/dxvk.log" 2>/dev/null | awk -F: '{s+=$NF} END{print s+0}')
    made=$(grep -c "input copy created" "$w/dxvk.log" 2>/dev/null); rel=$(grep -c "input copy released" "$w/dxvk.log" 2>/dev/null)
    img="-"; [[ -s "$w/out.png" ]] && img=$(sha256sum "$w/out.png" | cut -c1-16)
    printf "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n" "$name" "$copy" "$val" "$rc" "$verr" "${made:-0}" "${rel:-0}" "$img" >> "$R"
    echo "$name copy=$copy validation=$val rc=$rc validation_errors=$verr created=${made:-0} released=${rel:-0}"
  done; done
done
