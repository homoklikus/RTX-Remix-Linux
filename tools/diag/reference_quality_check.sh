#!/usr/bin/env bash
# Quality check before a new offscreen reference set is approved (stage 5).
# Renders converged path-traced images (reference mode, REF_FRAMES accumulated frames) of the
# three regression views with the binary that made the old references (FMA-contracting build)
# and with the current build. Compares old and candidate references with both (PSNR, SSIM,
# pixel statistics).
# Usage: tools/diag/reference_quality_check.sh <out> <old binary> <new binary> <old ref dir> <candidate dir>
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; OLD="$2"; NEW="$3"; REFOLD="$4"; REFNEW="$5"
REF_FRAMES="${REF_FRAMES:-2048}"
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
mkdir -p "$OUT"
sha256sum "$OLD" "$NEW" > "$OUT/binaries.sha256"
declare -A VIEW=([main]="domyslna domyslne" [camera]="alternatywna domyslne" [lighting]="domyslna alternatywne")
for b in old new; do
  bin="$OLD"; [[ $b == new ]] && bin="$NEW"
  for v in main camera lighting; do
    w="$OUT/work-$b-$v"; mkdir -p "$w/rtx-remix/logs" "$w/rtx-remix/captures"
    cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$w/rtx-remix/captures/" 2>/dev/null || true
    read -r cam light <<< "${VIEW[$v]}"
    (cd "$w" && env RTX_ENABLE_ASYNC_COMPILATION=0 RTX_INTEGRATE_INDIRECT_MODE=1 RTX_FRAME_TIME_DELTA_MS=16.667 \
       DXVK_USE_DENOISER_REFERENCE_MODE=1 RTX_ACCUMULATION_NUMBER_OF_FRAMES_TO_ACCUMULATE="$REF_FRAMES" \
       VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/nvidia_icd.json LD_LIBRARY_PATH="$PYPLUG:$USDLIB" \
       timeout 900 "$bin" 640 360 "$((REF_FRAMES + 8))" "$OUT/pt-$b-$v.png" "$cam" "$light" > "$w/stdout.log" 2>&1)
    echo "pt $b $v rc=$?"
  done
done
python3 - "$OUT" "$REFOLD" "$REFNEW" <<'PY'
import os, sys, json
import numpy as np
from PIL import Image
from skimage.metrics import structural_similarity
out, ro, rn = sys.argv[1:4]
L = lambda p: np.asarray(Image.open(p).convert("RGB"), dtype=np.float64)
def psnr(a, b):
    m = float(((a - b) ** 2).mean()); return 99.0 if m == 0 else 10 * np.log10(255 ** 2 / m)
def ssim(a, b): return float(structural_similarity(a, b, channel_axis=2, data_range=255))
res = {}
for v in ("main", "camera", "lighting"):
    old = L(os.path.join(ro, f"offscreen-{v}.png")); new = L(os.path.join(rn, f"offscreen-{v}.png"))
    d = np.abs(old - new); dm = d.max(axis=2)
    e = {"old_vs_new": {"psnr": psnr(old, new), "ssim": ssim(old, new), "mean_abs": float(d.mean()),
                         "max_abs": float(d.max()), "px_changed_pct": float((dm > 0).mean() * 100),
                         "px_gt2_pct": float((dm > 2).mean() * 100), "mean_signed_new_minus_old": float((new - old).mean())}}
    for b in ("old", "new"):
        p = os.path.join(out, f"pt-{b}-{v}.png")
        if os.path.exists(p):
            pt = L(p)
            e[f"vs_pt_{b}"] = {"old_ref_psnr": psnr(old, pt), "new_ref_psnr": psnr(new, pt),
                               "old_ref_ssim": ssim(old, pt), "new_ref_ssim": ssim(new, pt)}
    if os.path.exists(os.path.join(out, "pt-old-main.png")) and os.path.exists(os.path.join(out, f"pt-new-{v}.png")):
        e["pt_old_vs_pt_new_psnr"] = psnr(L(os.path.join(out, f"pt-old-{v}.png")), L(os.path.join(out, f"pt-new-{v}.png")))
    res[v] = e
json.dump(res, open(os.path.join(out, "quality.json"), "w"), indent=1)
for v, e in res.items():
    o = e["old_vs_new"]
    print(f"{v}: old vs new PSNR {o['psnr']:.2f} dB SSIM {o['ssim']:.5f} mean|d| {o['mean_abs']:.4f} max {o['max_abs']:.0f} "
          f"changed {o['px_changed_pct']:.2f}% >2: {o['px_gt2_pct']:.3f}% bias {o['mean_signed_new_minus_old']:+.4f}")
    for b in ("old", "new"):
        q = e.get(f"vs_pt_{b}")
        if q:
            print(f"   vs PT({b} build): old ref {q['old_ref_psnr']:.3f} dB / {q['old_ref_ssim']:.5f}, new ref {q['new_ref_psnr']:.3f} dB / {q['new_ref_ssim']:.5f}")
    if "pt_old_vs_pt_new_psnr" in e:
        print(f"   PT old build vs PT new build: {e['pt_old_vs_pt_new_psnr']:.2f} dB")
PY
