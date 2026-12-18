#!/usr/bin/env python3
"""Statistics and regression bounds for the nrd_orbit reference (stage 7, section 3).

Input: the directory of tools/diag/nrd_orbit_reference.sh with renders of a frozen reference
binary (label REF) and of other binaries. Method:
  * The REF renders are split by run number: runs 1, 4, 7, ... (a third) build the reference
    (mean image per saved frame), the other two thirds are held out. Every held-out REF render and every render of another binary
    is compared with that mean, so no render is compared with a mean that contains itself.
  * Per render: PSNR and SSIM of the final frame against the reference mean, and the temporal
    stability of the last saved frames: mean absolute frame-to-frame difference of (render -
    reference mean), i.e. flicker that the reference mean does not have.
  * Per binary: per-pixel standard deviation over its renders and the share of pixels that vary.
  * Bounds from the held-out REF renders (n renders):
      - single render: one-sided nonparametric tolerance bound, the k-th smallest PSNR (SSIM) such
        that at least 95 % of REF renders lie above it with 95 % confidence (binomial; 99 % coverage
        would need about 300 held-out renders);
      - batch of B renders (default 5): 0.1 % quantile of the median of B, from 100000 bootstrap
        resamples of the held-out REF values.
  * Distribution comparison of every other binary with held-out REF: Mann-Whitney U and two-sample
    Kolmogorov-Smirnov tests on PSNR, and the shift of the medians.
Output: stats.json and stats.txt in the input directory.
Usage: nrd_orbit_stats.py <dir> [REF label, default s6a] [batch size, default 5]
"""
import glob
import json
import os
import sys

import numpy as np
from PIL import Image
from scipy import stats
from skimage.metrics import structural_similarity

root = sys.argv[1]
ref_label = sys.argv[2] if len(sys.argv) > 2 else "s6a"
batch = int(sys.argv[3]) if len(sys.argv) > 3 else 5
rng = np.random.default_rng(12345)


def load(p):
    return np.asarray(Image.open(p).convert("RGB"), dtype=np.float64)


def psnr(a, b):
    m = float(((a - b) ** 2).mean())
    return 99.0 if m == 0 else 10 * np.log10(255 ** 2 / m)


def ssim(a, b):
    return float(structural_similarity(a, b, channel_axis=2, data_range=255))


ok = {}
for line in open(os.path.join(root, "results.tsv")).readlines()[1:]:
    label, run, rc, sha = line.split("\t")[:4]
    if rc == "0" and sha != "-":
        ok.setdefault(label, []).append(int(run))


def frames(label, run):
    d = os.path.join(root, label, f"run{run}")
    seq = sorted(glob.glob(os.path.join(d, "out_f*.png")))
    return [os.path.join(d, "out.png")], seq


ref_runs = sorted(ok[ref_label])
build = [r for r in ref_runs if r % 3 == 1]
held = [r for r in ref_runs if r % 3 != 1]
_, seq0 = frames(ref_label, build[0])
names = [os.path.basename(p) for p in seq0]
ref_final = np.mean([load(frames(ref_label, r)[0][0]) for r in build], axis=0)
ref_seq = [np.mean([load(os.path.join(root, ref_label, f"run{r}", n)) for r in build], axis=0) for n in names]


def evaluate(label, runs):
    rows = []
    finals = []
    for r in runs:
        img = load(frames(label, r)[0][0])
        finals.append(img)
        seq = [load(os.path.join(root, label, f"run{r}", n)) for n in names]
        res = [s - m for s, m in zip(seq, ref_seq)]
        flicker = float(np.mean([np.abs(res[i + 1] - res[i]).mean() for i in range(len(res) - 1)])) if len(res) > 1 else 0.0
        rows.append({"run": r, "psnr": psnr(img, ref_final), "ssim": ssim(img, ref_final), "flicker": flicker})
    st = np.std(finals, axis=0)
    spread = {"px_std_mean": float(st.mean()), "px_varying_pct": float((st.max(axis=2) > 0).mean() * 100),
              "px_std_gt1_pct": float((st.max(axis=2) > 1.0).mean() * 100),
              "distinct": len({f.tobytes() for f in finals})}
    return rows, spread


def tolerance_k(n, coverage=0.95, conf=0.95):
    # largest k with P(at least `coverage` of the population above the k-th smallest) >= conf:
    # the k-th order statistic is below the (1-coverage) quantile with probability
    # P(Bin(n, 1-coverage) >= k).
    k = 0
    for kk in range(1, n + 1):
        if stats.binom.sf(kk - 1, n, 1 - coverage) >= conf:
            k = kk
        else:
            break
    return k


out = {"reference": ref_label, "build_runs": len(build), "held_out_runs": len(held), "batch": batch,
       "saved_frames": names, "binaries": {}}
ref_rows, ref_spread = evaluate(ref_label, held)
ref_psnr = np.array([r["psnr"] for r in ref_rows])
ref_ssim = np.array([r["ssim"] for r in ref_rows])
k = tolerance_k(len(ref_rows))
bounds = {}
for name, vals in (("psnr", ref_psnr), ("ssim", ref_ssim)):
    srt = np.sort(vals)
    if k == 0:
        sys.exit(f"too few held-out renders ({len(vals)}) for a 95 %/95 % tolerance bound (at least 59 needed)")
    single = float(srt[k - 1])
    meds = np.median(rng.choice(vals, size=(100000, batch), replace=True), axis=1)
    bounds[name] = {"single_render_tolerance_bound": single, "tolerance_order_statistic": k,
                    "batch_median_bound_q0.001": float(np.quantile(meds, 0.001)),
                    "min": float(srt[0]), "median": float(np.median(vals)), "max": float(srt[-1])}
flick = np.array([r["flicker"] for r in ref_rows])
bounds["flicker"] = {"q0.99": float(np.quantile(flick, 0.99)), "max": float(flick.max()), "median": float(np.median(flick))}
out["bounds"] = bounds
out["binaries"][ref_label + " (held out)"] = {"renders": ref_rows, "spread": ref_spread}

lines = [f"nrd_orbit reference: {ref_label}, mean of {len(build)} renders (runs 1, 4, 7, ...), held out {len(held)}",
         f"single-render bounds (>= 95 % of reference renders above, 95 % confidence, order statistic {k} of {len(held)}): "
         f"PSNR {bounds['psnr']['single_render_tolerance_bound']:.2f} dB, SSIM {bounds['ssim']['single_render_tolerance_bound']:.5f}",
         f"batch bounds (median of {batch} renders, 0.1 % bootstrap quantile): PSNR {bounds['psnr']['batch_median_bound_q0.001']:.2f} dB, "
         f"SSIM {bounds['ssim']['batch_median_bound_q0.001']:.5f}",
         f"temporal flicker of held-out reference renders: median {bounds['flicker']['median']:.4f}, q0.99 {bounds['flicker']['q0.99']:.4f}",
         "",
         "binary            n    PSNR min/median/max        SSIM min/median        flicker med   px std  varying%  >1%   distinct  pass(single)  MWU p   KS p"]


def summary(label, rows, spread, compare):
    p = np.array([r["psnr"] for r in rows]); s = np.array([r["ssim"] for r in rows]); f = np.array([r["flicker"] for r in rows])
    passed = int(np.sum((p >= bounds["psnr"]["single_render_tolerance_bound"]) & (s >= bounds["ssim"]["single_render_tolerance_bound"])))
    mwu = ks = None
    if compare:
        mwu = float(stats.mannwhitneyu(p, ref_psnr, alternative="two-sided").pvalue)
        ks = float(stats.ks_2samp(p, ref_psnr).pvalue)
    lines.append(f"{label:16} {len(rows):4}  {p.min():6.2f}/{np.median(p):6.2f}/{p.max():6.2f}    {s.min():.5f}/{np.median(s):.5f}   "
                 f"{np.median(f):.4f}      {spread['px_std_mean']:.4f}  {spread['px_varying_pct']:6.2f}  {spread['px_std_gt1_pct']:5.2f}  "
                 f"{spread['distinct']:4}      {passed}/{len(rows)}       " + (f"{mwu:.3g}  {ks:.3g}" if compare else "-"))
    return {"passed_single": passed, "mannwhitney_p": mwu, "ks_p": ks, "psnr_median_shift": float(np.median(p) - np.median(ref_psnr)) if compare else 0.0}


out["binaries"][ref_label + " (held out)"].update(summary(ref_label + " held-out", ref_rows, ref_spread, False))
for label in sorted(ok):
    if label == ref_label:
        continue
    rows, spread = evaluate(label, sorted(ok[label]))
    res = summary(label, rows, spread, True)
    out["binaries"][label] = {"renders": rows, "spread": spread, **res}
json.dump(out, open(os.path.join(root, "stats.json"), "w"), indent=1)
open(os.path.join(root, "stats.txt"), "w").write("\n".join(lines) + "\n")
print("\n".join(lines))
