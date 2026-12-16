#!/usr/bin/env python3
"""Metrics for tools/tests/run_upscaler_evaluation.sh.

Compares every upscaler run with the native-resolution run of the same camera
motion: PSNR, mean absolute error, a gradient-based sharpness ratio (detail kept
relative to native) and temporal stability (mean change between the last
consecutive frames; for the orbiting camera the native run gives the expected
amount of change). Reads render resolution and frame time from the logs.
"""
import glob
import json
import os
import re
import sys

import numpy as np
from PIL import Image


def load(path):
    return np.asarray(Image.open(path).convert("RGB")).astype(np.float64)


def psnr(a, b):
    mse = np.mean((a - b) ** 2)
    return float(10 * np.log10(255.0 ** 2 / max(mse, 1e-9)))


def sharpness(a):
    g = a.mean(axis=2)
    gx = np.abs(np.diff(g, axis=1)).mean()
    gy = np.abs(np.diff(g, axis=0)).mean()
    return float(gx + gy)


def frames(out, name):
    fs = sorted(glob.glob(os.path.join(out, f"{name}_f[0-9][0-9][0-9][0-9].png")))
    final = os.path.join(out, f"{name}.png")
    return fs + ([final] if os.path.exists(final) else [])


def info(out, name):
    r = {}
    log = os.path.join(out, f"{name}.log")
    if os.path.exists(log):
        t = open(log, encoding="utf-8", errors="replace").read()
        m = re.search(r'"median_ms":([0-9.]+)', t)
        if m:
            r["median_frame_ms"] = float(m.group(1))
    dlog = os.path.join(out, f"{name}.dxvk.log")
    if os.path.exists(dlog):
        t = open(dlog, encoding="utf-8", errors="replace").read()
        m = re.findall(r"Temporal upscaler \(Linux, independent; XeSS slot\): (\d+)x(\d+) -> (\d+)x(\d+)", t)
        if m:
            r["render_resolution"] = f"{m[-1][0]}x{m[-1][1]}"
        r["errors"] = len(re.findall(r"\berr:", t))
    return r


def main():
    out = sys.argv[1]
    result = {}
    names = sorted({os.path.basename(p)[:-4] for p in glob.glob(os.path.join(out, "*.png"))
                    if not re.search(r"_f[0-9]{4}\.png$", p)})
    for name in names:
        motion = "orbit" if name.endswith("_orbit") else "static"
        ref = os.path.join(out, f"native_{motion}.png")
        img = load(os.path.join(out, name + ".png"))
        entry = dict(info(out, name))
        if os.path.exists(ref) and not name.startswith("native"):
            r = load(ref)
            entry["psnr_vs_native_db"] = round(psnr(img, r), 2)
            entry["mean_abs_vs_native"] = round(float(np.abs(img - r).mean()), 3)
            entry["sharpness_ratio"] = round(sharpness(img) / max(sharpness(r), 1e-9), 3)
        fs = frames(out, name)
        if len(fs) >= 2:
            seq = [load(f) for f in fs]
            entry["mean_frame_delta"] = round(float(np.mean([np.abs(seq[i + 1] - seq[i]).mean() for i in range(len(seq) - 1)])), 3)
        result[name] = entry
    json.dump(result, open(os.path.join(out, "metrics.json"), "w"), indent=2)
    for k, v in result.items():
        print(f"{k:24s} {v}")


if __name__ == "__main__":
    main()
