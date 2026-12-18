#!/usr/bin/env bash
# Stage 6 SHaRC audit: does the cache do real work? 640x360, 120 frames, RTX_INTEGRATE_INDIRECT_MODE=3.
#  - debug views of the cache itself (hash grid occupancy, queried radiance, update radiance,
#    number of bounces of query and update paths) saved as images; non-black share per view;
#  - update counters logged by RTX_DIAG_SHARC_STATS=1;
#  - the final image with the cache features switched off one at a time (no update, no resolve,
#    no queries via a huge voxel size) and Importance Sampling: if switching a feature off does not
#    change the image, that feature has no effect.
# Scenes: default and interior. Usage: tools/diag/sharc_audit.sh <out> [binary]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; BIN="${2:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}"
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
mkdir -p "$OUT"; sha256sum "$BIN" > "$OUT/binary.sha256"
run() { # name mode scene "conf|conf"
  local name="$1" mode="$2" scene="$3" conf="$4"
  local w="$OUT/work/$name"; mkdir -p "$w/rtx-remix/logs" "$w/rtx-remix/captures"
  cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$w/rtx-remix/captures/" 2>/dev/null
  : > "$w/rtx.conf"; if [[ -n "$conf" ]]; then IFS='|' read -ra l <<< "$conf"; printf "%s\n" "${l[@]}" > "$w/rtx.conf"; fi
  local rc=0
  (cd "$w" && exec env RTX_ENABLE_ASYNC_COMPILATION=0 RTX_INTEGRATE_INDIRECT_MODE="$mode" RTX_FRAME_TIME_DELTA_MS=16.667 \
     RTX_DIAG_SHARC_STATS=1 OFFSCREEN_SCENE="$scene" OFFSCREEN_UNORM_TARGET=1 LD_LIBRARY_PATH="$PYPLUG:$USDLIB" \
     timeout 600 "$BIN" 640 360 120 "$OUT/$name.png" domyslna domyslne > "$w/stdout.log" 2>&1) || rc=$?
  cp -p "$w/rtx-remix/logs/remix-dxvk.log" "$w/dxvk.log" 2>/dev/null
  rm -rf "${w:?}/rtx-remix"; rm -f "${w:?}"/*.dxvk-cache
  echo "$name rc=$rc $(grep -h 'SHaRC stats' "$w/dxvk.log" 2>/dev/null | tail -1 | sed 's/.*SHaRC stats/SHaRC stats/')"
}
for scene in default interior; do
  sc="$scene"; [[ "$scene" == default ]] && sc=""
  run "$scene-is" 0 "$sc" ""
  run "$scene-sharc" 3 "$sc" ""
  run "$scene-sharc-noupdate" 3 "$sc" "rtx.spatiallyHashedRadianceCache.enableUpdate = False"
  run "$scene-sharc-noresolve" 3 "$sc" "rtx.spatiallyHashedRadianceCache.enableResolve = False"
  run "$scene-sharc-combined" 3 "$sc" "rtx.spatiallyHashedRadianceCache.combineUpdateAndQuery = True"
  run "$scene-sharc-roughthr0" 3 "$sc" "rtx.spatiallyHashedRadianceCache.perceptualRoughnessThreshold = 0.0"
  for v in 612 614 615 616 613 610; do
    run "$scene-sharc-dv$v" 3 "$sc" "rtx.debugView = $v"
  done
done
python3 - "$OUT" <<'PY'
import os, sys
import numpy as np
from PIL import Image
out = sys.argv[1]
L = lambda n: np.asarray(Image.open(os.path.join(out, n + ".png")).convert("RGB"), dtype=np.float64)
def psnr(a, b):
    m = float(((a - b) ** 2).mean()); return 99.0 if m == 0 else 10 * np.log10(255 ** 2 / m)
for scene in ("default", "interior"):
    print(f"== {scene}")
    try:
        base = L(f"{scene}-sharc"); is_ = L(f"{scene}-is")
    except Exception as e:
        print("  missing", e); continue
    print(f"  SHaRC vs IS: PSNR {psnr(base, is_):.2f} dB, pixels differing {(np.abs(base - is_).max(axis=2) > 0).mean() * 100:.2f} %")
    for v in ("noupdate", "noresolve", "combined", "roughthr0"):
        try:
            a = L(f"{scene}-sharc-{v}")
            print(f"  SHaRC {v:<10} vs SHaRC: PSNR {psnr(a, base):.2f} dB, pixels differing {(np.abs(a - base).max(axis=2) > 0).mean() * 100:.2f} %")
        except Exception as e:
            print(f"  {v}: missing")
    for dv in (610, 612, 613, 614, 615, 616):
        try:
            a = L(f"{scene}-sharc-dv{dv}")
            print(f"  debug view {dv}: non-black {(a.max(axis=2) > 0).mean() * 100:.2f} %, mean {a.mean():.2f}")
        except Exception:
            print(f"  debug view {dv}: missing")
PY
