#!/usr/bin/env python3
"""Compares NRD renders with a statistical reference set (tools/native/make_nrd_reference.sh).

A render passes when its PSNR against the reference mean image is at least the lowest PSNR of the
reference runs minus MARGIN dB (default 1.0). The margin and the reference spread are printed, so a
failure shows how far outside the run-to-run spread the render is.
Reference sets with statistical bounds (stage 7, tools/diag/nrd_orbit_stats.py; reference.json
entry with "psnr_single_bound"): the render passes when PSNR and SSIM against the mean are at least
the one-sided 95 %/95 % tolerance bounds of the held-out reference renders (no margin).
Usage: check_nrd_reference.py <reference dir> <config> <render.png> [...] (pairs of config render)
Exit code: 0 all pass, 1 a render fails, 2 bad arguments.
"""
import json
import os
import sys

import numpy as np
from PIL import Image

if len(sys.argv) < 4 or (len(sys.argv) - 2) % 2:
    print(__doc__)
    sys.exit(2)
ref = sys.argv[1]
margin = float(os.environ.get("MARGIN", "1.0"))
meta = json.load(open(os.path.join(ref, "reference.json")))
ok = True
args = sys.argv[2:]
batch_psnr = {}
for cfg, png in zip(args[0::2], args[1::2]):
    mean = np.load(os.path.join(ref, f"{cfg}-mean.npy")).astype(np.float64)
    img = np.asarray(Image.open(png).convert("RGB"), dtype=np.float64)
    mse = float(((img - mean) ** 2).mean())
    p = 99.0 if mse == 0 else 10 * np.log10(255 ** 2 / mse)
    c = meta["configs"][cfg]
    if "psnr_single_bound" in c:
        from skimage.metrics import structural_similarity
        s = float(structural_similarity(img, mean, channel_axis=2, data_range=255))
        batch_psnr.setdefault(cfg, []).append(p)
        res = "PASS" if p >= c["psnr_single_bound"] and s >= c["ssim_single_bound"] else "FAIL"
        ok &= res == "PASS"
        print(f"{cfg}: {res} PSNR {p:.2f} dB (bound {c['psnr_single_bound']:.2f}), SSIM {s:.5f} "
              f"(bound {c['ssim_single_bound']:.5f}); 95 %/95 % tolerance bounds of {c['held_out']} reference renders")
        continue
    limit = c["psnr_vs_mean_min"] - margin
    res = "PASS" if p >= limit else "FAIL"
    ok &= res == "PASS"
    print(f"{cfg}: {res} PSNR vs reference mean {p:.2f} dB (limit {limit:.2f} = reference minimum "
          f"{c['psnr_vs_mean_min']:.2f} - margin {margin})")
for cfg, values in batch_psnr.items():
    c = meta["configs"][cfg]
    key = "batch20_median_psnr_bound_cool" if "batch20_median_psnr_bound_cool" in c else "batch20_median_psnr_bound"
    if len(values) >= 20 and key in c:
        med = float(np.median(values[:20]))
        res = "PASS" if med >= c[key] else "FAIL"
        ok &= res == "PASS"
        cond = f" (valid for renders started at GPU temperature <= {c['gpu_temp_split_c']} C)" if key.endswith("_cool") else ""
        print(f"{cfg}: batch {res} median PSNR of 20 renders {med:.2f} dB (bound {c[key]:.2f}){cond}")
    elif "batch20_median_psnr_bound" in c:
        print(f"{cfg}: batch check needs 20 renders ({len(values)} given), not evaluated")
sys.exit(0 if ok else 1)
