#!/usr/bin/env python3
"""Spread of repeated renders (output of tools/diag/rtxdi_fix_determinism.sh).

Per binary and configuration: distinct images, mean per-pixel standard deviation across
the runs (8-bit units), mean and maximum pairwise mean-absolute difference, share of pixels
that differ in any run. Between binaries: PSNR and mean absolute difference of the mean
images (systematic effect of a change, separated from run-to-run noise).
Usage: determinism_spread.py <determinism dir>
"""
import csv
import collections
import itertools
import os
import sys

import numpy as np
from PIL import Image

root = sys.argv[1]
rows = collections.defaultdict(list)
for r in csv.DictReader(open(os.path.join(root, "results.tsv")), delimiter="\t"):
    if r["rc"] == "0":
        rows[(r["binary"], r["config"])].append(r)

means = {}
print(f"{'binary':8} {'config':14} {'runs':>4} {'distinct':>8} {'px_std':>8} {'pair_mae':>9} {'pair_max':>9} {'px_varying%':>11}")
for (b, c), rs in sorted(rows.items()):
    imgs = np.stack([np.asarray(Image.open(os.path.join(root, b, c, "run" + r["run"], "out.png")).convert("RGB"), dtype=np.float32)
                     for r in rs])
    means[(b, c)] = imgs.mean(axis=0)
    std = imgs.std(axis=0).mean()
    pairs = [np.abs(imgs[i] - imgs[j]).mean() for i, j in itertools.combinations(range(len(imgs)), 2)][:190]
    varying = (imgs.max(axis=0) != imgs.min(axis=0)).any(axis=2).mean() * 100
    print(f"{b:8} {c:14} {len(rs):4d} {len({r['sha256'] for r in rs}):8d} {std:8.4f} {np.mean(pairs):9.4f} {np.max(pairs):9.4f} {varying:11.3f}")

bins = sorted({b for b, _ in rows})
if len(bins) == 2:
    a, b = bins
    print(f"\nmean image {a} vs {b}:")
    for c in sorted({c for _, c in rows}):
        if (a, c) in means and (b, c) in means:
            d = means[(a, c)] - means[(b, c)]
            mse = float((d ** 2).mean())
            psnr = 10 * np.log10(255 ** 2 / max(mse, 1e-12))
            print(f"  {c:14} mean_abs {np.abs(d).mean():.4f}  max {np.abs(d).max():.2f}  PSNR {psnr:.2f} dB")
