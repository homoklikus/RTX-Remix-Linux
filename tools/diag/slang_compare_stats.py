#!/usr/bin/env python3
"""Stage 7 section 6: native Slang shaders vs Wine-compiled shaders, several runs per binary.

Usage: slang_compare_stats.py <dir> <wine run dirs (comma)> <slang run dirs (comma)>
Image agreement: PSNR between final part-B images (B-<scene>-<integrator>.png) for every pair
of runs, grouped as wine-wine, slang-slang and wine-slang. Timing: median and p95 frame time of
part A per binary (median over runs; single runs show occasional 2-4x
outliers with both compilers)  and the slang/wine ratio per configuration.
"""
import csv, glob, itertools, os, statistics as st, sys
import numpy as np
from PIL import Image

base = sys.argv[1]
wine = sys.argv[2].split(","); slang = sys.argv[3].split(",")
def img(d, n):
    return np.asarray(Image.open(os.path.join(base, d, n)).convert("RGB"), dtype=np.float64)
def psnr(x, y):
    m = ((x - y) ** 2).mean()
    return 99.0 if m == 0 else 10 * np.log10(255.0 ** 2 / m)
names = sorted(os.path.basename(f) for f in glob.glob(os.path.join(base, wine[0], "B-*.png"))
               if "_f0" not in f)
groups = {"wine-wine": list(itertools.combinations(wine, 2)),
          "slang-slang": list(itertools.combinations(slang, 2)),
          "wine-slang": [(a, b) for a in wine for b in slang]}
print("image agreement, PSNR dB (mean / min over pairs)")
print("%-28s %18s %18s %18s" % ("image", *groups))
summary = {g: [] for g in groups}
for n in names:
    imgs = {d: img(d, n) for d in wine + slang}
    row = []
    for g, pairs in groups.items():
        v = [psnr(imgs[a], imgs[b]) for a, b in pairs]
        summary[g] += v
        row.append("%7.2f / %7.2f" % (st.mean(v), min(v)))
    print("%-28s %18s %18s %18s" % (n[2:-4], *row))
print("%-28s %18s %18s %18s" % ("ALL", *["%7.2f / %7.2f" % (st.mean(v), min(v)) for v in summary.values()]))

def load(d):
    return {(r["scene"], r["integrator"]): r for r in csv.DictReader(open(os.path.join(base, d, "results.tsv")), delimiter="\t")
            if r["part"] == "A" and r["rc"] == "0"}
W = [load(d) for d in wine]; S = [load(d) for d in slang]
print("\nframe time (part A), median over runs; ratio slang/wine")
rm, rp = [], []
for k in sorted(W[0]):
    val = lambda T, f: [float(t[k][f]) for t in T if k in t]
    wm = st.median(val(W, "median_ms")); sm = st.median(val(S, "median_ms"))
    wp = st.median(val(W, "p95_ms")); sp = st.median(val(S, "p95_ms"))
    wsd = len(val(S, "median_ms"))
    rm.append(sm / wm); rp.append(sp / wp)
    print("%-11s %-11s median %.3f / %.3f (slang runs %d) ratio %.3f | p95 %.3f / %.3f ratio %.3f" % (*k, wm, sm, wsd, sm / wm, wp, sp, sp / wp))
gm = lambda v: float(np.exp(np.mean(np.log(v))))
print("geometric mean ratio: median %.3f (slang slower in %d/%d), p95 %.3f" % (gm(rm), sum(r > 1 for r in rm), len(rm), gm(rp)))
