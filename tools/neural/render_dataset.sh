#!/usr/bin/env bash
# Renders the synthetic training/evaluation sequences of the neural appearance study with the native
# offscreen RTX Remix renderer: per frame the displayed image (PNG) and the G-buffers (albedo, world
# shading normal, linear view depth, screen-space motion vectors; raw dumps). Upscaling is off, so all
# buffers have the output resolution. Usage: render_dataset.sh <out> [width] [height] [frames]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; W="${2:-384}"; H="${3:-216}"; N="${4:-120}"
BIN="$ROOT/.data/native/dxvk-core/remix_offscreen_render"
export LD_LIBRARY_PATH="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins:$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
i=0
for scene in default interior manylights; do
  for cam in domyslna alternatywna; do
    for light in domyslne alternatywne; do
      i=$((i + 1)); S="$OUT/seq$(printf %02d $i)_${scene}_${cam}_${light}"; mkdir -p "$S/raw" "$S/rtx-remix/captures"
      cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$S/rtx-remix/captures/" 2>/dev/null
      printf 'rtx.upscalerType = 0\n' > "$S/rtx.conf"
      orbit=$(python3 -c "print(0.25 + 0.1 * $i)")
      ( cd "$S" && env OFFSCREEN_SCENE="${scene/default/}" OFFSCREEN_CAMERA_ORBIT="$orbit" \
          OFFSCREEN_SAVE_EVERY=1 OFFSCREEN_DUMP_RAW_DIR="$S/raw" OFFSCREEN_DUMP_RAW_FRAMES=every:1 \
          OFFSCREEN_DUMP_RAW_ONLY=m_primaryAlbedo,m_primaryWorldShadingNormal,m_primaryLinearViewZ,m_primaryScreenSpaceMotionVector \
          timeout 900 "$BIN" "$W" "$H" "$N" "$S/frame.png" "$cam" "$light" > "$S/render.log" 2>&1 )
      echo "$S rc=$? frames=$(ls "$S" | grep -c '^frame_f')"
    done
  done
done
