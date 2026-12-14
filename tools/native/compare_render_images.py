#!/usr/bin/env python3
"""Porownanie obrazow offscreen runtime (PNG) i statystyki jakosci.

Uzycie:
  tools/native/compare_render_images.py current.png reference.png [--require-exact]

Wypisuje metryki i zwraca 0, jesli wymiary sa zgodne, obraz nie jest czarny,
a przy --require-exact roznica pikseli wynosi 0.
"""
import argparse
import hashlib
import sys

import numpy as np
from PIL import Image


def load_rgb(path):
    image = Image.open(path).convert("RGB")
    return np.asarray(image, dtype=np.uint8)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("current")
    parser.add_argument("reference")
    parser.add_argument("--require-exact", action="store_true")
    args = parser.parse_args()

    cur = load_rgb(args.current)
    ref = load_rgb(args.reference)
    if cur.shape != ref.shape:
        print(f"FAIL shape current={cur.shape} reference={ref.shape}")
        return 1

    diff = np.abs(cur.astype(np.int16) - ref.astype(np.int16))
    exact = bool(np.all(diff == 0))
    nonblack = int(np.count_nonzero(np.any(cur != 0, axis=2)))
    total = int(cur.shape[0] * cur.shape[1])
    unique_colors = int(len(np.unique(cur.reshape(-1, 3), axis=0)))
    mean_rgb = cur.reshape(-1, 3).mean(axis=0)
    max_component = int(cur.max())
    variance = float(cur.astype(np.float64).var())

    print(
        "IMAGE"
        f" current={args.current}"
        f" reference={args.reference}"
        f" size={cur.shape[1]}x{cur.shape[0]}"
        f" sha256_current={sha256(args.current)}"
        f" sha256_reference={sha256(args.reference)}"
    )
    print(
        "STATS"
        f" exact={int(exact)}"
        f" mean_abs_diff={diff.mean():.6f}"
        f" max_abs_diff={int(diff.max())}"
        f" pct_pixels_gt10={(np.max(diff, axis=2) > 10).mean() * 100.0:.4f}"
        f" nonblack={nonblack}/{total}"
        f" mean_rgb={mean_rgb[0]:.2f},{mean_rgb[1]:.2f},{mean_rgb[2]:.2f}"
        f" max_component={max_component}"
        f" variance={variance:.2f}"
        f" unique_colors={unique_colors}"
    )

    ok = True
    # Camera variant has one expected black corner pixel in the stage III reference;
    # require >=99.9% non-black and report the exact count above.
    if nonblack < int(total * 0.999):
        print(f"FAIL: too many black pixels ({nonblack}/{total})")
        ok = False
    if unique_colors < 1000:
        print("FAIL: too few unique colors")
        ok = False
    if variance < 100.0:
        print("FAIL: image variance too low")
        ok = False
    if args.require_exact and not exact:
        print("FAIL: image differs from reference")
        ok = False
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
