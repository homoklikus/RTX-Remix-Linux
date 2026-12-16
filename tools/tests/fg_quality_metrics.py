#!/usr/bin/env python3
"""Image quality of frame generation: generated frames vs reference frames.

Usage: fg_quality_metrics.py <case dir> <n> <from> <count> <backend>

<case dir>/fg  : gen_<b>_<k>.ppm (k-th of n frames generated before rendered
                 frame b, b = from+1 .. from+count) and rendered_<R>.png
<case dir>/ref : rendered_<j>.png of the reference run (step / (n+1), no FG)

Time mapping (orbit angle per rendered frame S, frames counted from 1):
  FG rendered R          -> (R-1) S
  generated b, k         -> (b-2 + k/(n+1)) S   (between rendered b-1 and b,
                                                  verified from the captures)
  reference j            -> (j-1) S/(n+1)
so generated (b, k) corresponds to reference j = (b-2)(n+1) + k + 1 and
rendered R to j = (R-1)(n+1) + 1.

Baselines from the same rendered frames: "repeat" shows the previous rendered
frame (what is on screen without FG), "blend" cross-fades the two neighbours.
The noise floor compares FG-run rendered frames with the reference frame at the
same time (the two runs are separate path-traced sequences).

Pass: every requested generated frame was captured, presented frame counts
match the multiplier, and on average the generated frames are closer to the
reference than both baselines (strictly better than repeat by >= 1 dB).
"""
import os
import re
import sys

import numpy as np
from PIL import Image


def load(path):
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.float32)


def psnr(a, b):
    mse = float(((a - b) ** 2).mean())
    return 10.0 * np.log10(255.0 ** 2 / max(mse, 1e-9))


def luma(a):
    return 0.2126 * a[..., 0] + 0.7152 * a[..., 1] + 0.0722 * a[..., 2]


def ssim(a, b):
    """SSIM on luma with an 8x8 block mean (no SciPy dependency)."""
    x, y = luma(a), luma(b)
    h, w = (x.shape[0] // 8) * 8, (x.shape[1] // 8) * 8
    def blocks(z):
        return z[:h, :w].reshape(h // 8, 8, w // 8, 8)
    bx, by = blocks(x), blocks(y)
    mx, my = bx.mean(axis=(1, 3)), by.mean(axis=(1, 3))
    vx, vy = bx.var(axis=(1, 3)), by.var(axis=(1, 3))
    cxy = ((bx - mx[:, None, :, None]) * (by - my[:, None, :, None])).mean(axis=(1, 3))
    c1, c2 = (0.01 * 255) ** 2, (0.03 * 255) ** 2
    s = ((2 * mx * my + c1) * (2 * cxy + c2)) / ((mx ** 2 + my ** 2 + c1) * (vx + vy + c2))
    return float(s.mean())


def main():
    case, n, first, count, backend = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]), sys.argv[5]
    fg, ref = os.path.join(case, "fg"), os.path.join(case, "ref")
    fails = []

    result = ""
    log = os.path.join(case, "fg.log")
    if os.path.exists(log):
        m = re.search(r"^DLFG RESULT: (.*)$", open(log, errors="replace").read(), re.M)
        result = m.group(1) if m else ""
    r = dict(re.findall(r"(\w+)=([0-9.]+)", result))
    try:
        rendered, pr, pg = int(r["rendered"]), int(r["presented_rendered"]), int(r["presented_generated"])
        # The first rendered frame has no predecessor to interpolate from, so at most
        # n * (rendered - 1) frames can be generated (matters for these short runs).
        if pr < 0.98 * rendered or pg < 0.98 * n * (rendered - 1) or r.get("failed") != "0":
            fails.append(f"presented counts: {result}")
    except KeyError:
        fails.append("no DLFG RESULT line")

    per_k = {k: {"gen": [], "repeat": [], "blend": [], "ssim_gen": [], "ssim_repeat": []} for k in range(1, n + 1)}
    missing = 0
    offsets = []
    for b in range(first + 1, first + count + 1):
        prev_p, next_p = os.path.join(fg, f"rendered_{b - 1}.png"), os.path.join(fg, f"rendered_{b}.png")
        if not (os.path.exists(prev_p) and os.path.exists(next_p)):
            missing += n
            continue
        prev, nxt = load(prev_p), load(next_p)
        for k in range(1, n + 1):
            gp = os.path.join(fg, f"gen_{b}_{k}.ppm")
            j = (b - 2) * (n + 1) + k + 1
            rp = os.path.join(ref, f"rendered_{j}.png")
            if not (os.path.exists(gp) and os.path.exists(rp)):
                missing += 1
                continue
            g, t = load(gp), load(rp)
            # Alignment check: the best-matching reference frame must be the expected one.
            best_j, best_p = j, -1.0
            for jj in range(j - (n + 1), j + n + 2):
                pp = os.path.join(ref, f"rendered_{jj}.png")
                if os.path.exists(pp):
                    v = psnr(g, load(pp))
                    if v > best_p:
                        best_j, best_p = jj, v
            offsets.append(best_j - j)
            a = k / (n + 1)
            per_k[k]["gen"].append(psnr(g, t))
            per_k[k]["repeat"].append(psnr(prev, t))
            per_k[k]["blend"].append(psnr((1 - a) * prev + a * nxt, t))
            per_k[k]["ssim_gen"].append(ssim(g, t))
            per_k[k]["ssim_repeat"].append(ssim(prev, t))
    if missing:
        fails.append(f"{missing} generated/reference frames missing")

    floor = []
    for R in range(first, first + count + 1):
        fp, rp = os.path.join(fg, f"rendered_{R}.png"), os.path.join(ref, f"rendered_{(R - 1) * (n + 1) + 1}.png")
        if os.path.exists(fp) and os.path.exists(rp):
            floor.append(psnr(load(fp), load(rp)))

    def mean(v):
        return float(np.mean(v)) if v else float("nan")

    gen_all = [x for k in per_k for x in per_k[k]["gen"]]
    rep_all = [x for k in per_k for x in per_k[k]["repeat"]]
    bl_all = [x for k in per_k for x in per_k[k]["blend"]]
    line = (f"{backend} fg{n} ({n + 1}x): generated vs reference PSNR {mean(gen_all):.2f} dB "
            f"(repeat {mean(rep_all):.2f}, blend {mean(bl_all):.2f}, noise floor {mean(floor):.2f}) | "
            + " ".join(f"k{k} {mean(per_k[k]['gen']):.1f}/{mean(per_k[k]['repeat']):.1f}/{mean(per_k[k]['blend']):.1f}"
                       f" ssim {mean(per_k[k]['ssim_gen']):.3f}/{mean(per_k[k]['ssim_repeat']):.3f}" for k in per_k)
            + f" | align offsets {sorted(set(offsets))} | {result}")
    if offsets and any(o != 0 for o in offsets):
        fails.append(f"time alignment: best-matching reference offsets {sorted(set(offsets))} (expected 0); quality numbers not valid")
    elif gen_all:
        if mean(gen_all) < mean(rep_all) + 1.0:
            fails.append(f"generated frames not better than repeating the previous frame ({mean(gen_all):.2f} vs {mean(rep_all):.2f} dB)")
        if mean(gen_all) < mean(bl_all):
            fails.append(f"generated frames worse than a cross-fade ({mean(gen_all):.2f} vs {mean(bl_all):.2f} dB)")
    verdict = "PASS" if not fails else "FAIL: " + "; ".join(fails)
    print(f"{line} | {verdict}")
    return 0 if not fails else 1


if __name__ == "__main__":
    sys.exit(main())
