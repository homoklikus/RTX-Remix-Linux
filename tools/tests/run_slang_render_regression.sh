#!/usr/bin/env bash
# Render regression: RTX shaders from NVIDIA's Slang fork (Windows slangc under
# Wine, the default) vs the native public Slang 2026.24.1 with the project's fix
# (tools/native/build_slang_native.sh). Both runtimes are built from the same
# sources; only the shader headers differ:
#   wine:   .data/native/dxvk-core/remix_offscreen_render
#   native: .data/diag/build-provenance-20261218/dxvk-core-slangnative/remix_offscreen_render
#           (the build tree .data/native/dxvk-core-slangnative was removed on 2026-12-18;
#           SLANG_NATIVE_BIN overrides the path)
#           (NATIVE_BUILD_DIR + NATIVE_SHADERS_DIR=.data/native/dxvk-shaders-slang-native)
# Every case is rendered twice with each build. Path tracing is not bit-exact
# from run to run, so the run-to-run PSNR of the Wine build is the reference: the
# native build passes a case when PSNR(wine, native) is not more than 1 dB below
# it, when its own runs agree as well as the Wine runs do, and when the runtime
# log has no errors.
#
# Usage: tools/tests/run_slang_render_regression.sh [out dir]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="${1:-${RTX_TEST_RUN_DIR:+$RTX_TEST_RUN_DIR/slang-render}}"
OUT="${OUT:-$ROOT/.data/tmp/slang-render/run-$(date +%Y%m%d-%H%M%S)}"
mkdir -p "$OUT"
Q="$ROOT/tools/tests/nrc_quick_render.sh"
declare -A BIN=(
  [wine]="$ROOT/.data/native/dxvk-core/remix_offscreen_render"
  [native]="${SLANG_NATIVE_BIN:-$ROOT/.data/diag/build-provenance-20261218/dxvk-core-slangnative/remix_offscreen_render}"
)
for b in wine native; do [[ -x "${BIN[$b]}" ]] || { echo "FAIL: missing ${BIN[$b]}"; exit 1; }; done

# name | integrate indirect mode | rtx.conf lines (froxel volumetrics run in every case;
# dense_volumetrics makes their contribution large; alt_camera_light uses the
# alternative camera and lighting of the test scene)
CASES=(
  "importance|0|"
  "restir_gi|1|"
  "nrc|2|"
  "sharc|3|"
  "dense_volumetrics|1|rtx.volumetrics.transmittanceMeasurementDistanceMeters = 15"
  "alt_camera_light|1|"
  "temporal_upscaler|1|rtx.graphicsPreset = 4;rtx.dlssPreset = 2;rtx.upscalerType = 4;rtx.xess.preset = 2"
  "taau|1|rtx.graphicsPreset = 4;rtx.upscalerType = 3;rtx.resolutionScale = 0.5"
)
for c in "${CASES[@]}"; do
  IFS='|' read -r name mode conf <<< "$c"
  IFS=';' read -r -a lines <<< "$conf"
  for b in wine native; do
    for r in 1 2; do
      cam=domyslna; light=domyslne
      [[ "$name" == alt_camera_light ]] && cam=alternatywna && light=alternatywne
      OFFSCREEN_BIN="${BIN[$b]}" MODE="$mode" CAMERA="$cam" LIGHT="$light" timeout 300 "$Q" "$OUT" "${name}_${b}_$r" 120 "${lines[@]}" > /dev/null 2>&1
    done
  done
done

python3 - "$OUT" "${CASES[@]}" <<'PY'
import os, re, sys
import numpy as np
from PIL import Image
out, cases = sys.argv[1], [c.split("|")[0] for c in sys.argv[2:]]
def load(p): return np.asarray(Image.open(p).convert("RGB"), dtype=np.float32)
def psnr(a, b):
    m = float(((a - b) ** 2).mean()); return 99.0 if m == 0 else 10 * np.log10(255 ** 2 / m)
def errors(name):
    p = os.path.join(out, name + ".dxvk.log")
    return len(re.findall(r"\berr:", open(p, errors="replace").read())) if os.path.exists(p) else -1
fails = 0
print(f"{'case':22s} {'wine-wine':>9s} {'nat-nat':>8s} {'wine-nat':>8s}  errors w/n  verdict")
for c in cases:
    f = {k: os.path.join(out, f"{c}_{k}.png") for k in ("wine_1", "wine_2", "native_1", "native_2")}
    if not all(os.path.exists(p) for p in f.values()):
        print(f"{c:22s} missing images: {[k for k, p in f.items() if not os.path.exists(p)]}  FAIL"); fails += 1; continue
    w1, w2, n1, n2 = (load(f[k]) for k in ("wine_1", "wine_2", "native_1", "native_2"))
    ww, nn = psnr(w1, w2), psnr(n1, n2)
    wn = np.mean([psnr(w1, n1), psnr(w1, n2), psnr(w2, n1), psnr(w2, n2)])
    ew = max(errors(f"{c}_wine_1"), errors(f"{c}_wine_2")); en = max(errors(f"{c}_native_1"), errors(f"{c}_native_2"))
    ok = wn >= min(ww, 60.0) - 1.0 and nn >= min(ww, 60.0) - 1.0 and en == 0 and ew == 0
    fails += not ok
    print(f"{c:22s} {ww:9.2f} {nn:8.2f} {wn:8.2f}  {ew:3d}/{en:<3d}   {'PASS' if ok else 'FAIL'}")
print("RESULT " + ("OK" if fails == 0 else f"FAIL ({fails})"))
sys.exit(1 if fails else 0)
PY
