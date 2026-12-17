#!/usr/bin/env bash
# Locates the shaders whose native-Slang SPIR-V changes the rendered image (stage 5, section 8).
#
# The runtime embeds the shaders compiled by NVIDIA's Slang fork (Windows slangc under Wine).
# With RTX_DIAG_SHADER_OVERRIDE_DIR (rtx_shader_manager.h, Linux diagnostics) single shaders
# are replaced by the .spv files of another compiler at run time, so no rebuild is needed:
#   1. reference: embedded shaders, RTX_DIAG_SHADER_LOG=1 lists the shaders the case uses;
#   2. all:       every used shader from the native compiler (must match the native build);
#   3. one:       one used shader at a time from the native compiler.
# Every render uses a fixed frame time; cases whose reference repeats bit-exactly are
# compared bit for bit, others by PSNR against the run-to-run PSNR of the reference.
#
# Usage: tools/diag/slang_shader_locate.sh <out> <native .spv dir> [case ...]
#   cases: restir_gi (default), importance, alt_camera_light
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; NATIVE="$2"; shift 2
CASES=("$@"); [[ ${#CASES[@]} -eq 0 ]] && CASES=(restir_gi)
Q="$ROOT/tools/tests/nrc_quick_render.sh"
FRAMES="${FRAMES:-60}"
export RTX_FRAME_TIME_DELTA_MS=16.667 WIDTH="${WIDTH:-640}" HEIGHT="${HEIGHT:-360}"
mkdir -p "$OUT"
sha256sum "${OFFSCREEN_BIN:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}" > "$OUT/binary.sha256"

render() {  # render <case> <name> [override dir]
  local c="$1" name="$2" dir="${3:-}" mode=1 cam=domyslna light=domyslne
  [[ "$c" == importance ]] && mode=0
  [[ "$c" == alt_camera_light ]] && cam=alternatywna && light=alternatywne
  if [[ -n "$dir" ]]; then
    RTX_DIAG_SHADER_OVERRIDE_DIR="$dir" MODE="$mode" CAMERA="$cam" LIGHT="$light" timeout 300 "$Q" "$OUT" "$name" "$FRAMES" > /dev/null 2>&1
  else
    RTX_DIAG_SHADER_LOG=1 MODE="$mode" CAMERA="$cam" LIGHT="$light" timeout 300 "$Q" "$OUT" "$name" "$FRAMES" > /dev/null 2>&1
  fi
  rm -rf "$OUT/work-$name"
}

for c in "${CASES[@]}"; do
  render "$c" "${c}_ref1"
  render "$c" "${c}_ref2"
  grep -ho "\[diag\] shader: .*" "$OUT/${c}_ref1.dxvk.log" "$OUT/${c}_ref1.log" 2>/dev/null \
    | sed 's/.*\[diag\] shader: //' | sort -u > "$OUT/${c}_shaders.txt"
  all="$OUT/override-${c}-all"; mkdir -p "$all"
  : > "$OUT/${c}_missing.txt"
  while read -r s; do
    if [[ -f "$NATIVE/$s.spv" ]]; then cp "$NATIVE/$s.spv" "$all/"; else echo "$s" >> "$OUT/${c}_missing.txt"; fi
  done < "$OUT/${c}_shaders.txt"
  render "$c" "${c}_all" "$all"
  while read -r s; do
    [[ -f "$NATIVE/$s.spv" ]] || continue
    one="$OUT/override-one"; rm -rf "$one"; mkdir -p "$one"; cp "$NATIVE/$s.spv" "$one/"
    render "$c" "${c}_one_$s" "$one"
  done < "$OUT/${c}_shaders.txt"
done

python3 - "$OUT" "${CASES[@]}" <<'PY'
import glob, os, re, sys
import numpy as np
from PIL import Image
out, cases = sys.argv[1], sys.argv[2:]
def load(p): return np.asarray(Image.open(p).convert("RGB"), dtype=np.float64)
def psnr(a, b):
    m = float(((a - b) ** 2).mean()); return 99.0 if m == 0 else 10 * np.log10(255 ** 2 / m)
with open(os.path.join(out, "summary.txt"), "w") as f:
    for c in cases:
        r1, r2 = load(f"{out}/{c}_ref1.png"), load(f"{out}/{c}_ref2.png")
        used = open(f"{out}/{c}_shaders.txt").read().split()
        missing = open(f"{out}/{c}_missing.txt").read().split()
        f.write(f"== {c}: {len(used)} shaders used, {len(missing)} without native .spv {missing}\n")
        f.write(f"reference run-to-run PSNR {psnr(r1, r2):.2f} ({'bit-exact' if (r1 == r2).all() else 'not bit-exact'})\n")
        if os.path.exists(f"{out}/{c}_all.png"):
            a = load(f"{out}/{c}_all.png")
            f.write(f"all native: PSNR {psnr(r1, a):.2f}, max |d| {np.abs(a - r1).max():.0f}, changed px {(np.abs(a - r1).max(axis=2) > 0).mean() * 100:.3f}%\n")
        rows = []
        for p in sorted(glob.glob(f"{out}/{c}_one_*.png")):
            s = os.path.basename(p)[len(c) + 5:-4]
            img = load(p)
            d = np.abs(img - r1)
            rows.append((psnr(r1, img), s, d.max(), (d.max(axis=2) > 0).mean() * 100))
        failed = sorted(set(used) - set(missing) - {r[1] for r in rows})
        f.write(f"single-shader renders: {len(rows)}, failed renders: {failed}\n")
        for ps, s, mx, ch in sorted(rows):
            if ps < 99:
                f.write(f"  {s:50s} PSNR {ps:6.2f} max|d| {mx:4.0f} changed {ch:7.3f}%\n")
        f.write(f"  shaders without effect: {sum(1 for r in rows if r[0] >= 99)}\n\n")
print(open(os.path.join(out, "summary.txt")).read())
PY
