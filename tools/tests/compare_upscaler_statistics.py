#!/usr/bin/env python3
"""Compares two upscaler statistics runs (tools/tests/run_upscaler_statistics.sh), e.g. before
and after a fix, and attributes the run-to-run spread.

Usage: compare_upscaler_statistics.py <A dir> <B dir> [labels A B]
For every regime/motion/preset: median and std of PSNR vs reference (static) or vs native
(orbit), SSIM, flicker, distinct images, failed attempts, and the share of the spread of A that
is gone in B: 1 - std_B / std_A of the main quality metric.
"""
import json
import os
import sys

a_dir, b_dir = sys.argv[1], sys.argv[2]
la, lb = (sys.argv[3], sys.argv[4]) if len(sys.argv) > 4 else ("A", "B")
A = json.load(open(os.path.join(a_dir, "statistics.json")))
B = json.load(open(os.path.join(b_dir, "statistics.json")))


def g(d, k, f="median"):
    v = d.get(k)
    return v.get(f) if isinstance(v, dict) else None


def fmt(v, w=8, p=3):
    return f"{v:{w}.{p}f}" if isinstance(v, (int, float)) else " " * (w - 1) + "-"


print(f"A = {la}: {a_dir}\nB = {lb}: {b_dir}")
print("reference A:", A.get("reference"), "\nreference B:", B.get("reference"))
for regime in ("fixed", "wall"):
    for motion in ("static", "orbit"):
        pa, pb = A.get(regime, {}).get(motion, {}), B.get(regime, {}).get(motion, {})
        if not pa and not pb:
            continue
        metric = "psnr_ref" if motion == "static" else "psnr_native"
        print(f"\n== {regime} / {motion}   (metric {metric}; spread removed = 1 - std_B/std_A)")
        print(f"{'preset':16s} {'med A':>8s} {'med B':>8s} {'std A':>8s} {'std B':>8s} {'removed':>8s} "
              f"{'distA':>5s} {'distB':>5s} {'failA':>5s} {'failB':>5s} {'ms A':>8s} {'ms B':>8s} {'flk A':>8s} {'flk B':>8s}")
        for p in sorted(set(pa) | set(pb)):
            x, y = pa.get(p, {}), pb.get(p, {})
            sa, sb = g(x, metric, "std"), g(y, metric, "std")
            rem = (1 - sb / sa) if (sa and sb is not None and sa > 0) else None
            print(f"{p:16s} {fmt(g(x, metric))} {fmt(g(y, metric))} {fmt(sa, 8, 4)} {fmt(sb, 8, 4)} {fmt(rem, 8, 2)} "
                  f"{x.get('distinct_images', '-'):>5} {y.get('distinct_images', '-'):>5} "
                  f"{(x.get('failed_attempts', 0) or 0) + (x.get('failed_runs', 0) or 0):>5} "
                  f"{(y.get('failed_attempts', 0) or 0) + (y.get('failed_runs', 0) or 0):>5} "
                  f"{fmt(g(x, 'median_ms'))} {fmt(g(y, 'median_ms'))} {fmt(g(x, 'flicker'), 8, 4)} {fmt(g(y, 'flicker'), 8, 4)}")
