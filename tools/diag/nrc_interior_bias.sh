#!/usr/bin/env bash
# NRC positive bias in the closed interior scene (stage 5, section 7): which setting changes it.
# 1280x720, interior scene, NRC (mode 2), final frame compared with the scene's path-traced
# reference from the NRC scene study. Then the adaptation runs of the study again with
# OFFSCREEN_UNORM_TARGET=1 (saved intermediate frames are only correct with a UNORM target).
# Usage: tools/diag/nrc_interior_bias.sh <study dir> <out>
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
STUDY="$1"; OUT="$2"; mkdir -p "$OUT"
BIN="${OFFSCREEN_BIN:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}"
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
run() { # name mode frames "conf lines|..." [env...]
  local name="$1" mode="$2" frames="$3" conf="$4"; shift 4
  local w="$OUT/work/$name"; mkdir -p "$w/rtx-remix/logs" "$w/rtx-remix/captures"
  cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$w/rtx-remix/captures/" 2>/dev/null
  : > "$w/rtx.conf"; if [[ -n "$conf" ]]; then IFS='|' read -ra l <<< "$conf"; printf "%s\n" "${l[@]}" > "$w/rtx.conf"; fi
  (cd "$w" && exec env RTX_ENABLE_ASYNC_COMPILATION=0 RTX_INTEGRATE_INDIRECT_MODE="$mode" RTX_FRAME_TIME_DELTA_MS=16.667 \
     LD_LIBRARY_PATH="$PYPLUG:$USDLIB" "$@" timeout 900 "$BIN" 1280 720 "$frames" "$OUT/$name.png" domyslna domyslne > "$w/stdout.log" 2>&1)
  local rc=$?; cp -p "$w/rtx-remix/logs/remix-dxvk.log" "$w/dxvk.log" 2>/dev/null
  rm -rf "${w:?}/rtx-remix"; rm -f "${w:?}"/*.dxvk-cache
  echo "$name rc=$rc"
}
I=OFFSCREEN_SCENE=interior
run nrc_base 2 240 "" $I
run nrc_f960 2 960 "" $I
run nrc_frozen 2 240 "rtx.neuralRadianceCache.trainCache = False" $I
run nrc_selfatt05 2 240 "rtx.neuralRadianceCache.selfTrainingAttenuation = 0.5" $I
run nrc_unbiased_selftrain1 2 240 "rtx.neuralRadianceCache.proportionUnbiasedToSelfTrain = 1.0" $I
run nrc_noboost 2 240 "rtx.neuralRadianceCache.boostEmissives = False" $I
run nrc_irradiance_off 2 240 "rtx.neuralRadianceCache.learnIrradiance = False" $I
run nrc_term0 2 240 "rtx.neuralRadianceCache.terminationHeuristicThreshold = 0.0" $I
run is_base 0 240 "" $I
# adaptation with a UNORM target (geometry move / light switch at frame 120)
for m in 0 1 2 3; do
  run dyn_m$m "$m" 240 "" OFFSCREEN_UNORM_TARGET=1 OFFSCREEN_SAVE_EVERY=4 OFFSCREEN_GEOMETRY_MOVE_FRAME=120
  run sw_m$m "$m" 240 "" OFFSCREEN_UNORM_TARGET=1 OFFSCREEN_SAVE_EVERY=4 OFFSCREEN_LIGHT_SWITCH_FRAME=120
done
python3 - "$STUDY" "$OUT" <<'PY'
import glob, os, re, sys
import numpy as np
from PIL import Image
study, out = sys.argv[1:3]
L = lambda p: np.asarray(Image.open(p).convert("RGB"), dtype=np.float64)
def psnr(a, b):
    m = float(((a - b) ** 2).mean()); return 99.0 if m == 0 else 10 * np.log10(255 ** 2 / m)
ref = L(os.path.join(study, "B-interior-ref.png"))
print("interior, final frame vs path-traced reference")
for p in sorted(glob.glob(os.path.join(out, "nrc_*.png")) + glob.glob(os.path.join(out, "is_*.png"))):
    if "_f0" in p: continue
    a = L(p); print(f"  {os.path.basename(p)[:-4]:<26} PSNR {psnr(a, ref):6.2f}  bias {(a - ref).mean():+7.3f}  MAE {np.abs(a - ref).mean():6.3f}")
names = {"0": "IS", "1": "ReSTIR GI", "2": "NRC", "3": "SHaRC"}
for tag, refname, title in (("dyn", "B-dynamic-ref.png", "geometry move"), ("sw", "B-lightswitch-ref.png", "light switch")):
    R = L(os.path.join(study, refname))
    print(f"\nadaptation after {title} at frame 120 (PSNR vs reference of the changed state)")
    pick = (116, 120, 124, 128, 136, 152, 184, 236)
    print("  frame      " + " ".join(f"{n:>6}" for n in pick))
    for m, n in names.items():
        vals = {}
        for f in glob.glob(os.path.join(out, f"{tag}_m{m}_f[0-9][0-9][0-9][0-9].png")):
            vals[int(re.search(r"_f(\d{4})", f).group(1))] = psnr(L(f), R)
        print(f"  {n:<10} " + " ".join(f"{vals.get(k, float('nan')):6.2f}" for k in pick))
PY
