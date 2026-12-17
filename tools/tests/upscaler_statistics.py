#!/usr/bin/env python3
"""Statistics for tools/tests/run_upscaler_statistics.sh.

Per run (final frame, 8-bit sRGB output as the user sees it):
  psnr_ref, ssim_ref    against converged path tracing (static camera only)
  psnr_native           against the native run of the same regime/motion/run index
  edge_psnr_ref         PSNR on the 10 % of pixels with the strongest reference gradients
                        (aliasing, blurred or broken edges)
  artifact_px_pct       share of pixels whose error against the reference exceeds 24/255 in
                        any channel (ghosting, disocclusion holes, fireflies)
  sharpness_ratio       mean gradient relative to the reference (static) or native (orbit)
  flicker               static camera: mean absolute change between the last saved frames
                        (0 = perfectly stable); orbit: |delta - native delta|
  median_ms, p95_ms     frame time after warm-up (BENCHMARK_JSON)
Across the runs of one case: median, minimum, maximum, standard deviation, percentiles
5/25/75/95 and the number of distinct output images (determinism).
"""
import glob
import json
import os
import re
import sys

import numpy as np
from PIL import Image
from skimage.metrics import structural_similarity

PRESETS = ["native", "tue_ultraperf", "tue_performance", "tue_balanced", "tue_quality", "taau_half", "dlss_rr"]


def load(p):
    return np.asarray(Image.open(p).convert("RGB"), dtype=np.float64)


def psnr(a, b, mask=None):
    d = (a - b) ** 2
    mse = d[mask].mean() if mask is not None else d.mean()
    return float(10 * np.log10(255.0 ** 2 / max(mse, 1e-12)))


def grad(a):
    g = a.mean(axis=2)
    gx = np.zeros_like(g); gy = np.zeros_like(g)
    gx[:, :-1] = np.abs(np.diff(g, axis=1)); gy[:-1, :] = np.abs(np.diff(g, axis=0))
    return gx + gy


def ssim(a, b):
    return float(structural_similarity(a, b, channel_axis=2, data_range=255.0, gaussian_weights=True, sigma=1.5))


def frames(run):
    # Saved intermediate frames only. The final image (out.png) comes from the frame that takes
    # the RTX screenshot, which the runtime leaves without its own sRGB conversion (upstream
    # workaround TREX-553), while the intermediate frames are sRGB-encoded twice with the
    # default sRGB target. Mixing them made the "flicker" metric measure that encoding step
    # (about 43/255) instead of temporal change. The intermediate frames are encoded
    # consistently with each other, so their differences remain a relative stability measure.
    return sorted(glob.glob(os.path.join(run, "out_f[0-9][0-9][0-9][0-9].png")))


def timing(run):
    t = open(os.path.join(run, "stdout.log"), errors="replace").read()
    m = re.search(r"BENCHMARK_JSON (\{.*\})", t)
    return json.loads(m.group(1)) if m else {}


def errors(run):
    p = os.path.join(run, "dxvk.log")
    return len(re.findall(r"\berr:", open(p, errors="replace").read())) if os.path.exists(p) else -1


def stats(v):
    v = np.asarray([x for x in v if x is not None and np.isfinite(x)], dtype=np.float64)
    if v.size == 0:
        return None
    p = np.percentile(v, [5, 25, 50, 75, 95])
    return {"n": int(v.size), "median": float(p[2]), "min": float(v.min()), "max": float(v.max()),
            "std": float(v.std(ddof=1)) if v.size > 1 else 0.0,
            "p5": float(p[0]), "p25": float(p[1]), "p75": float(p[3]), "p95": float(p[4])}


def main():
    out = sys.argv[1]
    refs = sorted(glob.glob(os.path.join(out, "reference-*")), key=lambda p: -int(p.rsplit("-", 1)[1]))
    ref = load(os.path.join(refs[0], "out.png")) if refs else None
    report = {"reference": {}}
    if len(refs) > 1:
        half = load(os.path.join(refs[1], "out.png"))
        report["reference"] = {"frames": os.path.basename(refs[0]),
                               "psnr_full_vs_half": psnr(ref, half), "ssim_full_vs_half": ssim(ref, half)}
    edge = None
    if ref is not None:
        g = grad(ref)
        edge = g >= np.percentile(g, 90)
        ref_sharp = g.mean()

    for regime in ("fixed", "wall"):
        for motion in ("static", "orbit"):
            for p in PRESETS:
                # runN only; runN.failed-K are crashed attempts that were repeated (failures.tsv)
                runs = sorted((r for r in glob.glob(os.path.join(out, regime, motion, p, "run*"))
                               if re.fullmatch(r"run[0-9]+", os.path.basename(r))),
                              key=lambda s: int(s.rsplit("run", 1)[1]))
                failed_attempts = len(glob.glob(os.path.join(out, regime, motion, p, "run*.failed-*")))
                if not runs:
                    continue
                per = []
                hashes = set()
                for run in runs:
                    img_p = os.path.join(run, "out.png")
                    if not os.path.exists(img_p):
                        per.append({"failed": True}); continue
                    hashes.add(open(img_p, "rb").read().__hash__())
                    img = load(img_p)
                    e = {"errors": errors(run)}
                    tm = timing(run)
                    e["median_ms"] = tm.get("median_ms"); e["p95_ms"] = tm.get("p95_ms")
                    nat_p = os.path.join(out, regime, motion, "native", os.path.basename(run), "out.png")
                    nat = load(nat_p) if os.path.exists(nat_p) else None
                    if nat is not None and p != "native":
                        e["psnr_native"] = psnr(img, nat)
                    seq = [load(f) for f in frames(run)]
                    deltas = [np.abs(seq[i + 1] - seq[i]).mean() for i in range(len(seq) - 1)]
                    if motion == "static" and ref is not None:
                        e["psnr_ref"] = psnr(img, ref)
                        e["ssim_ref"] = ssim(img, ref)
                        e["edge_psnr_ref"] = psnr(img, ref, edge)
                        e["artifact_px_pct"] = float((np.abs(img - ref).max(axis=2) > 24).mean() * 100)
                        e["sharpness_ratio"] = float(grad(img).mean() / ref_sharp)
                        e["flicker"] = float(np.mean(deltas)) if deltas else None
                    else:
                        if nat is not None:
                            e["sharpness_ratio"] = float(grad(img).mean() / max(grad(nat).mean(), 1e-9))
                            nseq = [load(f) for f in frames(os.path.dirname(nat_p))]
                            nd = [np.abs(nseq[i + 1] - nseq[i]).mean() for i in range(len(nseq) - 1)]
                            if deltas and nd and p != "native":
                                e["flicker"] = float(abs(np.mean(deltas) - np.mean(nd)))
                    per.append(e)
                keys = sorted({k for e in per for k in e if k not in ("failed",)})
                summary = {k: stats([e.get(k) for e in per]) for k in keys}
                summary["distinct_images"] = len(hashes)
                summary["failed_runs"] = sum(1 for e in per if e.get("failed"))
                summary["failed_attempts"] = failed_attempts
                report.setdefault(regime, {}).setdefault(motion, {})[p] = summary

    json.dump(report, open(os.path.join(out, "statistics.json"), "w"), indent=1)
    print("reference:", report["reference"])
    cols = ["psnr_ref", "ssim_ref", "edge_psnr_ref", "artifact_px_pct", "psnr_native", "sharpness_ratio", "flicker", "median_ms"]
    for regime in ("fixed", "wall"):
        for motion in ("static", "orbit"):
            sec = report.get(regime, {}).get(motion, {})
            if not sec:
                continue
            print(f"\n== {regime} / {motion}   (median [min..max] sd; distinct images)")
            for p in PRESETS:
                if p not in sec:
                    continue
                s = sec[p]
                parts = []
                for c in cols:
                    if s.get(c):
                        v = s[c]
                        parts.append(f"{c}={v['median']:.4g}[{v['min']:.4g}..{v['max']:.4g}]sd{v['std']:.2g}")
                print(f"  {p:16} distinct={s['distinct_images']:2d} fail={s['failed_runs']} " + " ".join(parts))
    return 0


if __name__ == "__main__":
    sys.exit(main())
