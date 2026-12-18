#!/usr/bin/env python3
"""Metrics for tools/diag/nrc_scene_study.sh.

Part A: median frame time per scene/mode/resolution and, for NRC, its GPU cost split.
Part B: every mode's final 720p frame against the scene's converged path-traced reference:
PSNR, SSIM, mean absolute error and mean signed error (bias), 8-bit sRGB after tone mapping.
For dynamic/lightswitch: PSNR of every saved frame against the reference of the changed state
(adaptation curve; frames before the change compare against the changed state too).
Writes quality.json; prints tables.
Usage: nrc_scene_study_metrics.py <study dir>
"""
import csv
import glob
import json
import os
import re
import sys

import numpy as np
from PIL import Image
from skimage.metrics import structural_similarity

out = sys.argv[1]
MODES = {"0": "IS", "1": "ReSTIR GI", "2": "NRC", "3": "SHaRC"}


def load(p):
    return np.asarray(Image.open(p).convert("RGB"), dtype=np.float64)


def psnr(a, b):
    m = float(((a - b) ** 2).mean())
    return 99.0 if m == 0 else 10 * np.log10(255 ** 2 / m)


rows = list(csv.DictReader(open(os.path.join(out, "results.tsv")), delimiter="\t"))
res = {"timing": [], "quality": {}, "adaptation": {}}

print("Part A: median frame time [ms] (NRC GPU ms/frame: inference / record build / training / optimiser)")
for r in rows:
    if r["part"] != "A":
        continue
    res["timing"].append(r)
    split = ""
    if r["mode"] == "2" and r["nrc_total_ms"] not in ("-", ""):
        split = (f"  NRC {r['nrc_total_ms']} = inf {r['nrc_infer_ms']} + build {r['nrc_build_ms']}"
                 f" + train {r['nrc_train_ms']} + adam {r['nrc_adam_ms']}")
    print(f"  {r['resolution']:>10} {r['scene']:<11} {MODES.get(r['mode'], r['mode']):<9} rc={r['rc']:>3}"
          f" median {r['median_ms']:>8} p95 {r['p95_ms']:>8}{split}")

print("\nPart B: final frame vs converged path-traced reference, 1280x720")
scenes = []
for r in rows:
    if r["part"] == "B" and r["scene"] not in scenes:
        scenes.append(r["scene"])
for s in scenes:
    ref = os.path.join(out, f"B-{s}-ref.png")
    if not os.path.exists(ref):
        print(f"  {s}: no reference")
        continue
    R = load(ref)
    res["quality"][s] = {}
    for m, name in MODES.items():
        p = os.path.join(out, f"B-{s}-m{m}.png")
        if not os.path.exists(p):
            continue
        A = load(p)
        q = {"psnr": round(psnr(A, R), 3),
             "ssim": round(float(structural_similarity(A, R, channel_axis=2, data_range=255)), 5),
             "mean_abs": round(float(np.abs(A - R).mean()), 3), "bias": round(float((A - R).mean()), 3)}
        res["quality"][s][name] = q
        print(f"  {s:<11} {name:<9} PSNR {q['psnr']:6.2f} dB  SSIM {q['ssim']:.4f}"
              f"  MAE {q['mean_abs']:6.3f}  bias {q['bias']:+7.3f}")
        frames = sorted(glob.glob(os.path.join(out, f"B-{s}-m{m}_f[0-9][0-9][0-9][0-9].png")))
        if frames:
            curve = [(int(re.search(r"_f(\d{4})\.png$", f).group(1)), round(psnr(load(f), R), 3)) for f in frames]
            res["adaptation"].setdefault(s, {})[name] = curve
for s, by in res["adaptation"].items():
    print(f"\nAdaptation ({s}): PSNR vs reference of the changed state, by frame")
    ns = [n for n, _ in next(iter(by.values()))]
    pick = [n for n in ns if n in (116, 124, 128, 136, 152, 184, 236)]
    print("  frame      " + " ".join(f"{n:>7}" for n in pick))
    for name, curve in by.items():
        d = dict(curve)
        print(f"  {name:<10} " + " ".join(f"{d.get(n, float('nan')):7.2f}" for n in pick))
json.dump(res, open(os.path.join(out, "quality.json"), "w"), indent=1)
