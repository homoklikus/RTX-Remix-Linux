#!/usr/bin/env bash
# Creates a new, versioned offscreen reference set (stage 5) without touching earlier sets.
# Renders every regression view RUNS times (independent processes) with the current binary,
# requires all runs of a view to be bit-identical, and writes the images, SHA256SUMS, the build
# and system configuration, and the quality comparison with the previous set.
# Usage: tools/native/make_reference_set.sh <name> <previous set dir> <quality.json>
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
NAME="$1"; PREV="$2"; QUALITY="$3"
RUNS="${RUNS:-20}"; WIDTH=640; HEIGHT=360; FRAMES=40
BIN="${OFFSCREEN_BIN:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}"
DEST="$ROOT/.data/native/$NAME"
if [[ -e "$DEST" ]]; then echo "exists, not overwritten: $DEST" >&2; exit 1; fi
WORK="$ROOT/.data/tmp/reference-set-$NAME"; mkdir -p "$WORK"
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
declare -A VIEW=([main]="domyslna domyslne" [camera]="alternatywna domyslne" [lighting]="domyslna alternatywne")
for v in main camera lighting; do
  read -r cam light <<< "${VIEW[$v]}"
  : > "$WORK/$v-hashes.txt"
  for i in $(seq 1 "$RUNS"); do
    w="$WORK/work-$v-$i"; mkdir -p "$w/rtx-remix/logs" "$w/rtx-remix/captures"
    cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$w/rtx-remix/captures/" 2>/dev/null || true
    (cd "$w" && env RTX_ENABLE_ASYNC_COMPILATION=0 RTX_INTEGRATE_INDIRECT_MODE=1 \
       VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/nvidia_icd.json LD_LIBRARY_PATH="$PYPLUG:$USDLIB" \
       timeout 300 "$BIN" "$WIDTH" "$HEIGHT" "$FRAMES" "$WORK/$v-$i.png" "$cam" "$light" > "$w/stdout.log" 2>&1) \
      || { echo "render $v $i failed" >&2; exit 1; }
    sha256sum "$WORK/$v-$i.png" | awk '{print $1}' >> "$WORK/$v-hashes.txt"
  done
  n=$(sort -u "$WORK/$v-hashes.txt" | wc -l)
  echo "$v: $RUNS runs, distinct images: $n"
  [[ "$n" == 1 ]] || { echo "not repeatable: $v" >&2; exit 1; }
done
mkdir -p "$DEST"
for v in main camera lighting; do cp -p "$WORK/$v-1.png" "$DEST/offscreen-$v.png"; done
(cd "$DEST" && sha256sum offscreen-*.png > SHA256SUMS)
o="$ROOT/.data/native/dxvk-core/obj/src_dxvk_rtx_render_rtx_camera.cpp.o"
{
  echo "Reference set: $NAME (created $(date -Iseconds))"
  echo "Previous set (kept unchanged): ${PREV#"$ROOT"/}"
  echo "Renders: $WIDTH x $HEIGHT, $FRAMES frames, ReSTIR GI (RTX_INTEGRATE_INDIRECT_MODE=1), synchronous compilation,"
  echo "  $RUNS independent processes per view, all bit-identical"
  echo "Binary: $(sha256sum "$BIN" | awk '{print $1}')  ${BIN#"$ROOT"/}"
  echo "Root commit: $(git -C "$ROOT" rev-parse HEAD)   dxvk-remix: $(git -C "$ROOT/sources/dxvk-remix" rev-parse HEAD)"
  echo "Compiler: $(gcc --version | head -1)"
  echo "Compile flags (DW_AT_producer of rtx_camera.cpp.o): $(readelf --debug-dump=info "$o" 2>/dev/null | grep -m1 DW_AT_producer | grep -o -- '-m[a-z0-9=_.-]*\|-ffp-contract=[a-z]*\|-O[0-9s]' | tr '\n' ' ')"
  echo "FMA instructions in the binary: $(objdump -d --no-show-raw-insn "$BIN" 2>/dev/null | grep -c -E '\svfn?m(add|sub)')"
  echo "GPU / driver / VBIOS: $(nvidia-smi --query-gpu=name,driver_version,vbios_version --format=csv,noheader)"
  echo "Kernel: $(uname -r)"
  echo "Shaders: $(ls "$ROOT/.data/native/dxvk-shaders/rtx_shaders" | wc -l) files from NVIDIA Slang fork (Wine), .data/native/dxvk-shaders"
} > "$DEST/CONFIG.txt"
cp -p "$QUALITY" "$DEST/quality-vs-previous.json"
cat > "$DEST/README.txt" <<EOF
Offscreen regression references without FMA contraction (stage 5).
Why the previous set differs: it was rendered by binaries built with -mavx512f, whose CPU code
contains EVEX FMA instructions (GCC -ffp-contract=fast). Current builds contain none
(-march=x86-64-v2 -ffp-contract=off). Evidence: docs/referencje-offscreen-etap5.md.
Quality against converged path tracing is unchanged (quality-vs-previous.json).
EOF
python3 - "$PREV" "$DEST" >> "$DEST/README.txt" <<'PY'
import sys, numpy as np
from PIL import Image
from skimage.metrics import structural_similarity
L = lambda p: np.asarray(Image.open(p).convert("RGB"), dtype=np.float64)
for v in ("main", "camera", "lighting"):
    a, b = L(f"{sys.argv[1]}/offscreen-{v}.png"), L(f"{sys.argv[2]}/offscreen-{v}.png")
    d = np.abs(a - b); m = ((a - b) ** 2).mean()
    print(f"{v}: vs previous PSNR {10*np.log10(255**2/m):.2f} dB, SSIM {structural_similarity(a, b, channel_axis=2, data_range=255):.5f}, "
          f"mean |d| {d.mean():.4f}, max {d.max():.0f}, pixels changed {(d.max(axis=2) > 0).mean()*100:.2f} %, > 2: {(d.max(axis=2) > 2).mean()*100:.3f} %")
PY
cat "$DEST/README.txt"; cat "$DEST/CONFIG.txt"
