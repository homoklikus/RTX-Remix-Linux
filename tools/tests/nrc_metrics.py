#!/usr/bin/env python3
"""Metrics for tools/tests/run_nrc_evaluation.sh (independent Linux NRC).

Writes metrics.json next to the images and prints a summary. Image values are
8-bit sRGB after tone mapping, as written by the offscreen renderer.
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


def diff(a, b):
    d = np.abs(a - b)
    return {"mean_abs": round(float(d.mean()), 3), "p99_abs": round(float(np.percentile(d, 99)), 2),
            "psnr_db": round(float(10 * np.log10(255.0 ** 2 / max(np.mean((a - b) ** 2), 1e-9))), 2),
            "mean_luma_delta": round(float(a.mean() - b.mean()), 3)}


def temporal(out, name):
    frames = sorted(glob.glob(os.path.join(out, f"{name}_f[0-9][0-9][0-9][0-9].png")))
    final = os.path.join(out, f"{name}.png")
    if os.path.exists(final):
        frames.append(final)
    if len(frames) < 2:
        return None
    imgs = [load(f) for f in frames]
    deltas = [float(np.abs(imgs[i + 1] - imgs[i]).mean()) for i in range(len(imgs) - 1)]
    flicker = [float(np.percentile(np.abs(imgs[i + 1] - imgs[i]), 99)) for i in range(len(imgs) - 1)]
    return {"frames": len(imgs), "mean_frame_delta": round(float(np.mean(deltas)), 3),
            "p99_frame_delta": round(float(np.mean(flicker)), 2)}


def runtime_info(out, name):
    info = {}
    log = os.path.join(out, f"{name}.log")
    if os.path.exists(log):
        text = open(log, encoding="utf-8", errors="replace").read()
        m = re.search(r'"median_ms":([0-9.]+)', text)
        if m:
            info["median_frame_ms"] = float(m.group(1))
    dlog = os.path.join(out, f"{name}.dxvk.log")
    if os.path.exists(dlog):
        text = open(dlog, encoding="utf-8", errors="replace").read()
        info["nrc_active"] = "Integrate Indirect Mode: Neural Radiance Cache - activated" in text
        info["independent_nrc"] = "[independent NRC]" in text
        info["errors"] = len(re.findall(r"\berr:", text))
    return info


def main():
    out = sys.argv[1]
    m = {"pairs": {}, "temporal": {}, "runtime": {}}
    pairs = [("nrc", "importance"), ("nrc", "restir"), ("restir", "importance"),
             ("nrc_frozen", "importance"), ("nrc", "nrc_frozen"), ("nrc_f30", "importance"),
             ("nrc_nrcresolver", "nrc"), ("nrc_cam", "importance_cam"), ("nrc_light", "importance_light")]
    for a, b in pairs:
        pa, pb = os.path.join(out, a + ".png"), os.path.join(out, b + ".png")
        if os.path.exists(pa) and os.path.exists(pb):
            m["pairs"][f"{a}_vs_{b}"] = diff(load(pa), load(pb))
    for name in ("importance", "restir", "nrc"):
        t = temporal(out, name)
        if t:
            m["temporal"][name] = t
    for png in sorted(glob.glob(os.path.join(out, "*.png"))):
        name = os.path.basename(png)[:-4]
        if re.search(r"_f[0-9]{4}$", name):
            continue
        m["runtime"][name] = runtime_info(out, name)
    with open(os.path.join(out, "metrics.json"), "w", encoding="utf-8") as f:
        json.dump(m, f, indent=2)
    for k, v in m["pairs"].items():
        print(f"{k:32s} mean_abs {v['mean_abs']:7.3f}  p99 {v['p99_abs']:6.1f}  PSNR {v['psnr_db']:6.2f} dB  dLuma {v['mean_luma_delta']:+.3f}")
    for k, v in m["temporal"].items():
        print(f"temporal {k:12s} mean frame delta {v['mean_frame_delta']:.3f}  p99 {v['p99_frame_delta']:.1f} ({v['frames']} frames)")
    for k, v in m["runtime"].items():
        print(f"runtime {k:18s} {v}")


if __name__ == "__main__":
    main()
