#!/usr/bin/env python3
"""Compares NRD renders with a statistical reference set (tools/native/make_nrd_reference.sh).

A render passes when its PSNR against the reference mean image is at least the lowest PSNR of the
reference runs minus MARGIN dB (default 1.0). The margin and the reference spread are printed, so a
failure shows how far outside the run-to-run spread the render is.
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
for cfg, png in zip(args[0::2], args[1::2]):
    mean = np.load(os.path.join(ref, f"{cfg}-mean.npy")).astype(np.float64)
    img = np.asarray(Image.open(png).convert("RGB"), dtype=np.float64)
    mse = float(((img - mean) ** 2).mean())
    p = 99.0 if mse == 0 else 10 * np.log10(255 ** 2 / mse)
    limit = meta["configs"][cfg]["psnr_vs_mean_min"] - margin
    res = "PASS" if p >= limit else "FAIL"
    ok &= res == "PASS"
    print(f"{cfg}: {res} PSNR vs reference mean {p:.2f} dB (limit {limit:.2f} = reference minimum "
          f"{meta['configs'][cfg]['psnr_vs_mean_min']:.2f} - margin {margin})")
sys.exit(0 if ok else 1)
