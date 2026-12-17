#!/usr/bin/env python3
"""Compares two runs of tools/diag/offscreen_reboot_diag.sh (e.g. before and after a reboot).

For every (binary, case): are the PNG hashes inside each run identical, and do they match
between the runs; for differing images: mean/max absolute difference and changed pixels.
For the raw buffer dumps: per frame, which buffers differ, how many texels and by how much,
so the first frame and the first buffers with a difference can be named.

Usage: offscreen_diag_compare.py <matrix A> <matrix B> [--reference <png>]
"""
import argparse
import collections
import csv
import os
import sys

import numpy as np
from PIL import Image

# VkFormat -> numpy dtype and channel count for the formats the dumps contain.
FORMATS = {
    76: (np.float16, 1), 83: (np.float16, 2), 97: (np.float16, 4),
    100: (np.float32, 1), 103: (np.float32, 2), 109: (np.float32, 4),
    98: (np.uint32, 1), 74: (np.uint16, 1), 81: (np.uint16, 2), 95: (np.uint16, 4),
    37: (np.uint8, 4), 44: (np.uint8, 4), 9: (np.uint8, 1), 16: (np.uint8, 2),
    101: (np.uint32, 2), 107: (np.uint32, 4), 99: (np.int32, 1),
}


def results(matrix):
    rows = collections.defaultdict(list)
    with open(os.path.join(matrix, "results.tsv")) as f:
        for r in csv.DictReader(f, delimiter="\t"):
            rows[(r["binary"], r["case"])].append(r)
    return rows


def image(path):
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.int16)


def img_diff(a, b):
    d = np.abs(image(a) - image(b))
    return d.mean(), int(d.max()), int((d.max(axis=2) > 0).sum())


def raw_index(d):
    idx = {}
    p = os.path.join(d, "index.tsv")
    if not os.path.exists(p):
        return idx
    for line in open(p):
        fr, name, fmt, w, h, dep, es = line.rstrip("\n").split("\t")
        idx[(int(fr), name)] = (int(fmt), int(w), int(h), int(dep), int(es))
    return idx


def raw_diff(pa, pb, meta):
    fmt, w, h, dep, es = meta
    a = np.fromfile(pa, dtype=np.uint8)
    b = np.fromfile(pb, dtype=np.uint8)
    if a.size != b.size:
        return {"size_mismatch": True}
    texels = a.reshape(-1, es)
    texels_b = b.reshape(-1, es)
    changed = int(np.any(texels != texels_b, axis=1).sum())
    out = {"changed_texels": changed, "texels": texels.shape[0]}
    if changed and fmt in FORMATS:
        dt, ch = FORMATS[fmt]
        va = a.view(dt).astype(np.float64)
        vb = b.view(dt).astype(np.float64)
        fin = np.isfinite(va) & np.isfinite(vb)
        d = np.abs(va - vb)[fin]
        out["max_abs"] = float(d.max()) if d.size else float("nan")
        out["mean_abs"] = float(d.mean()) if d.size else float("nan")
        scale = np.abs(va[fin]).max() if fin.any() else 0.0
        out["max_rel_to_range"] = float(out["max_abs"] / scale) if scale else float("nan")
        out["nonfinite_mismatch"] = int((np.isfinite(va) != np.isfinite(vb)).sum())
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--reference", help="also compare base renders with this PNG")
    args = ap.parse_args()
    ra, rb = results(args.a), results(args.b)

    print("== PNG cases (A vs B)")
    print(f"{'binary':8} {'case':18} {'A uniq':>6} {'B uniq':>6} {'A=B':>5}  mean_abs max  changed_px")
    for key in sorted(set(ra) | set(rb)):
        sa = {r["sha256"] for r in ra.get(key, []) if r["rc"] == "0"}
        sb = {r["sha256"] for r in rb.get(key, []) if r["rc"] == "0"}
        bad = [r for r in ra.get(key, []) + rb.get(key, []) if r["rc"] != "0"]
        same = sa == sb and len(sa) == 1
        line = f"{key[0]:8} {key[1]:18} {len(sa):>6} {len(sb):>6} {'yes' if same else 'NO':>5}"
        if not same and sa and sb:
            pa = os.path.join(args.a, key[0], key[1], "run1", "out.png")
            pb = os.path.join(args.b, key[0], key[1], "run1", "out.png")
            if os.path.exists(pa) and os.path.exists(pb):
                m, mx, n = img_diff(pa, pb)
                line += f"  {m:8.4f} {mx:3d} {n:10d}"
        if bad:
            line += f"  rc!=0 in {len(bad)} run(s)"
        print(line)

    if args.reference:
        print("== base renders vs reference", args.reference)
        for name, d in (("A", args.a), ("B", args.b)):
            for binary in sorted({k[0] for k in (ra if name == "A" else rb)}):
                p = os.path.join(d, binary, "base", "run1", "out.png")
                if os.path.exists(p):
                    m, mx, n = img_diff(p, args.reference)
                    print(f"  {name} {binary:8} mean_abs {m:.6f} max {mx} changed_px {n}")

    for binary in sorted({k[0] for k in ra} & {k[0] for k in rb}):
        da = os.path.join(args.a, binary, "raw-dumps")
        db = os.path.join(args.b, binary, "raw-dumps")
        ia, ib = raw_index(da), raw_index(db)
        if not ia or not ib:
            continue
        print(f"== raw buffers {binary}: A vs B (buffers in dump order; only differing ones)")
        for frame in sorted({k[0] for k in ia}):
            names = [k[1] for k in ia if k[0] == frame]
            diffs = []
            for n in names:
                if (frame, n) not in ib:
                    diffs.append((n, {"missing_in_B": True}))
                    continue
                r = raw_diff(os.path.join(da, f"f{frame:03d}_{n}.raw"),
                             os.path.join(db, f"f{frame:03d}_{n}.raw"), ia[(frame, n)])
                if r.get("changed_texels") or r.get("size_mismatch"):
                    diffs.append((n, r))
            print(f"  frame {frame}: {len(diffs)} of {len(names)} buffers differ")
            for n, r in diffs:
                if "changed_texels" in r:
                    extra = ""
                    if "max_abs" in r:
                        extra = (f" max_abs {r['max_abs']:.6g} mean_abs {r['mean_abs']:.3g}"
                                 f" max_rel {r['max_rel_to_range']:.3g} nonfinite_mismatch {r['nonfinite_mismatch']}")
                    print(f"    {n:58} {r['changed_texels']:7d}/{r['texels']} texels{extra}")
                else:
                    print(f"    {n:58} {r}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
