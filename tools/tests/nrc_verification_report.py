#!/usr/bin/env python3
"""Report for tools/tests/run_nrc_verification.sh: convergence curves, quality against the
converged path-traced reference, adaptation after a light or geometry change, frame time,
peak GPU memory and the NRC training trace.

Usage: nrc_verification_report.py <out> <switch frame>
Writes <out>/report.json, convergence_<scenario>.png, nrc_training.png, comparison_<scenario>.png
"""
import glob
import json
import os
import re
import sys

import numpy as np
from PIL import Image
from skimage.metrics import structural_similarity

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

OUT, SWITCH = sys.argv[1], int(sys.argv[2])
COLORS = {"is": "#7f7f7f", "restir_gi": "#1f77b4", "nrc": "#d62728", "sharc": "#2ca02c",
          "nrc_notrain": "#ff9896", "nrc_noquery": "#9467bd"}


def load(p):
    return np.asarray(Image.open(p).convert("RGB"), dtype=np.float64)


def psnr(a, b):
    m = float(((a - b) ** 2).mean())
    return 99.0 if m == 0 else 10 * np.log10(255 ** 2 / m)


def ssim(a, b):
    return float(structural_similarity(a, b, channel_axis=2, data_range=255))


def bench(run):
    p = os.path.join(run, "stdout.log")
    if not os.path.exists(p):
        return {}
    m = re.search(r"BENCHMARK_JSON (\{.*\})", open(p, errors="replace").read())
    return json.loads(m.group(1)) if m else {}


def num(path):
    try:
        return float(open(path).read().strip())
    except (OSError, ValueError):
        return None


def stat(v):
    v = np.asarray([x for x in v if x is not None and np.isfinite(x)], dtype=np.float64)
    if v.size == 0:
        return None
    return {"n": int(v.size), "median": float(np.median(v)), "mean": float(v.mean()),
            "std": float(v.std(ddof=1)) if v.size > 1 else 0.0, "min": float(v.min()), "max": float(v.max())}


def frames_of(run):
    fs = []
    for p in glob.glob(os.path.join(run, "out_f[0-9][0-9][0-9][0-9].png")):
        fs.append((int(p[-8:-4]), p))
    final = os.path.join(run, "out.png")
    return sorted(fs), final


refs = {}
for name in ("static", "light", "geometry", "static-half"):
    p = os.path.join(OUT, "reference", name, "out.png")
    if os.path.exists(p):
        refs[name] = load(p)

report = {"switch_frame": SWITCH, "reference": {}}
if "static" in refs and "static-half" in refs:
    report["reference"]["static_full_vs_half_psnr"] = psnr(refs["static"], refs["static-half"])

scenarios = [s for s in ("static", "light", "geometry", "orbit") if os.path.isdir(os.path.join(OUT, s))]
lines = []
for sc in scenarios:
    modes = sorted(os.listdir(os.path.join(OUT, sc)))
    report[sc] = {}
    fig = plt.figure(figsize=(8, 4.5)) if sc != "orbit" else None
    for m in modes:
        runs = sorted(r for r in glob.glob(os.path.join(OUT, sc, m, "run*")) if re.fullmatch(r"run\d+", os.path.basename(r)))
        per = []
        curves = []
        for run in runs:
            e = {"rc": num(os.path.join(run, "rc.txt")), "vram_peak_mib": num(os.path.join(run, "vram_peak_mib.txt"))}
            b = bench(run)
            e["median_ms"] = b.get("median_ms")
            e["p95_ms"] = b.get("p95_ms")
            fs, final = frames_of(run)
            if not os.path.exists(final):
                e["failed"] = True
                per.append(e)
                continue
            img = load(final)
            if sc == "static":
                ref_after = refs.get("static")
            elif sc in ("light", "geometry"):
                ref_after = refs.get(sc)
            else:
                ref_after = None
            curve = []
            for f, p in fs:
                ref = refs.get("static") if (sc in ("light", "geometry") and f <= SWITCH) else ref_after
                if ref is not None:
                    curve.append((f, psnr(load(p), ref)))
            if ref_after is not None:
                e["psnr_ref_final"] = psnr(img, ref_after)
                e["ssim_ref_final"] = ssim(img, ref_after)
                if sc in ("light", "geometry"):
                    after = [c for c in curve if c[0] > SWITCH]
                    before = [c for c in curve if c[0] <= SWITCH]
                    if before and after:
                        level = before[-1][1]
                        e["psnr_before_switch"] = level
                        e["psnr_first_after_switch"] = after[0][1]
                        # frames until the curve is back within 0.5 dB of its final value
                        final_v = after[-1][1]
                        rec = next((f for f, v in after if v >= final_v - 0.5), None)
                        e["frames_to_recover"] = (rec - SWITCH) if rec is not None else None
            if sc == "orbit":
                seq = sorted(glob.glob(os.path.join(run, "out_f*.png")))
                imgs = [load(p) for p in seq]
                e["temporal_delta"] = float(np.mean([np.abs(imgs[i + 1] - imgs[i]).mean() for i in range(len(imgs) - 1)])) if len(imgs) > 1 else None
            tr = os.path.join(run, "nrc_trace.tsv")
            if os.path.exists(tr):
                rows = [l.rstrip("\n").split("\t") for l in open(tr) if l.strip()]
                hdr, data = rows[0], rows[1:]
                col = {h: i for i, h in enumerate(hdr)}
                it = [float(r[col["iterations"]]) for r in data if len(r) == len(hdr)]
                rec = [float(r[col["training_records"]]) for r in data if len(r) == len(hdr)]
                chg = [float(r[col["param_mean_abs_change"]]) for r in data
                       if len(r) == len(hdr) and r[col["param_mean_abs_change"]] not in ("", "nan") and float(r[col["param_mean_abs_change"]]) >= 0]
                e["nrc_frames_traced"] = len(it)
                e["nrc_frames_with_training"] = int(sum(1 for x in it if x > 0))
                e["nrc_mean_records"] = float(np.mean(rec)) if rec else None
                e["nrc_weight_change_nonzero"] = int(sum(1 for x in chg if x > 0))
                e["nrc_weight_change_samples"] = len(chg)
            per.append(e)
            if curve:
                curves.append(curve)
        keys = sorted({k for e in per for k in e if k not in ("failed",)})
        summ = {k: stat([e.get(k) for e in per]) for k in keys}
        summ["runs"] = len(per)
        summ["failed"] = sum(1 for e in per if e.get("failed"))
        report[sc][m] = summ
        if fig is not None and curves:
            n = min(len(c) for c in curves)
            xs = [c[i][0] for c in curves[:1] for i in range(n)]
            ys = np.array([[c[i][1] for i in range(n)] for c in curves])
            med = np.median(ys, axis=0)
            plt.plot(xs, med, label=m, color=COLORS.get(m))
            if len(curves) > 1:
                plt.fill_between(xs, ys.min(axis=0), ys.max(axis=0), color=COLORS.get(m), alpha=0.15)
    if fig is not None:
        if sc in ("light", "geometry"):
            plt.axvline(SWITCH, color="k", lw=0.8, ls="--")
        plt.xlabel("frame")
        plt.ylabel("PSNR vs converged path-traced reference [dB]")
        plt.title(f"Convergence, scenario '{sc}' (median of runs, band = min..max)")
        plt.grid(alpha=0.3)
        plt.legend(fontsize=8)
        plt.tight_layout()
        plt.savefig(os.path.join(OUT, f"convergence_{sc}.png"), dpi=110)
        plt.close(fig)
    # comparison strip: reference + final image of run1 per mode
    tiles, labels = [], []
    ref_key = {"static": "static", "light": "light", "geometry": "geometry"}.get(sc)
    if ref_key in refs:
        tiles.append(refs[ref_key]); labels.append("reference")
    for m in modes:
        p = os.path.join(OUT, sc, m, "run1", "out.png")
        if os.path.exists(p):
            tiles.append(load(p)); labels.append(m)
    if tiles:
        fig, axs = plt.subplots(1, len(tiles), figsize=(3.2 * len(tiles), 2.2))
        axs = np.atleast_1d(axs)
        for ax, t, l in zip(axs, tiles, labels):
            ax.imshow(t.astype(np.uint8)); ax.set_title(l, fontsize=9); ax.axis("off")
        plt.tight_layout()
        plt.savefig(os.path.join(OUT, f"comparison_{sc}.png"), dpi=100)
        plt.close(fig)

# NRC training trace (static scenario, run1)
tr = os.path.join(OUT, "static", "nrc", "run1", "nrc_trace.tsv")
if os.path.exists(tr):
    rows = [l.rstrip("\n").split("\t") for l in open(tr) if l.strip()]
    hdr, data = rows[0], [r for r in rows[1:] if len(r) == len(rows[0])]
    col = {h: i for i, h in enumerate(hdr)}
    f = [int(r[col["frame"]]) for r in data]
    fig, axs = plt.subplots(3, 1, figsize=(8, 7), sharex=True)
    axs[0].plot(f, [float(r[col["loss"]]) for r in data], lw=0.8); axs[0].set_ylabel("training loss"); axs[0].set_yscale("log")
    axs[1].plot(f, [float(r[col["iterations"]]) for r in data], lw=0.8, label="iterations")
    axs[1].plot(f, [float(r[col["training_records"]]) / 1000 for r in data], lw=0.8, label="records / 1000"); axs[1].legend(fontsize=8)
    ch = [(int(r[col["frame"]]), float(r[col["param_mean_abs_change"]])) for r in data
          if r[col["param_mean_abs_change"]] not in ("", "nan") and float(r[col["param_mean_abs_change"]]) >= 0]
    if ch:
        axs[2].plot([c[0] for c in ch], [c[1] for c in ch], "o-", ms=2, lw=0.8)
    axs[2].set_ylabel("mean |dW| per 8 frames"); axs[2].set_xlabel("frame")
    for a in axs:
        a.grid(alpha=0.3)
    plt.tight_layout(); plt.savefig(os.path.join(OUT, "nrc_training.png"), dpi=110); plt.close(fig)

json.dump(report, open(os.path.join(OUT, "report.json"), "w"), indent=1)
print("reference:", report["reference"])
cols = ["psnr_ref_final", "ssim_ref_final", "psnr_first_after_switch", "frames_to_recover", "temporal_delta",
        "median_ms", "vram_peak_mib", "nrc_frames_with_training"]
for sc in scenarios:
    print(f"\n== {sc}")
    print(f"{'mode':12s} " + " ".join(f"{c[:16]:>17s}" for c in cols) + "  failed")
    for m, s in report[sc].items():
        cells = []
        for c in cols:
            v = s.get(c)
            cells.append(f"{v['median']:9.3f}±{v['std']:6.3f}" if v else " " * 17)
        print(f"{m:12s} " + " ".join(f"{x:>17s}" for x in cells) + f"  {s['failed']}/{s['runs']}")
