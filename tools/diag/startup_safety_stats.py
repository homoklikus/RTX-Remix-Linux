#!/usr/bin/env python3
"""Start-up time, stutter and stability per compile-safety mode (stage 7, section 1).

Input: a tools/diag/startup_backend_compare.sh directory with kit_safety_<mode> variants (logs with
HDREMIX_DEBUG_FRAMES=1). Per variant: runs, crashes (exit code 139/134), other failures, test
duration, HdRemix devices created (one per runtime start), frames rendered, per-frame CPU-side time (render + sync + transfer, from the
"[HdRemix] frame" lines), frames above 50 and 100 ms (stutter) in the first 300 frames of each
HdRemix start, and when the start-up throttle was released.
Usage: startup_safety_stats.py <dir>
"""
import glob
import os
import re
import sys

import numpy as np

root = sys.argv[1]
frame_re = re.compile(r"\[HdRemix\] frame (\d+) .* render ([\d.]+) ms sync ([\d.]+) ms transfer ([\d.]+) ms")
release_re = re.compile(r"start-up compile throttle released after ([\d.]+) s \(([^)]*)\)")
device_re = re.compile(r"\[HdRemix\] pipeline compile safety: ")
rows = {}
for line in open(os.path.join(root, "results.tsv")).readlines()[1:]:
    p = line.rstrip("\n").split("\t")
    rows.setdefault(p[0], []).append((int(p[1]), int(p[2]) if p[2].lstrip("-").isdigit() else -1, int(p[3])))

print("variant              runs  crashes  other  duration med  devices  frames/test  frame ms p50/p95/p99/max   >50ms  >100ms  (per start, first 300)  throttle release s (median)")
for v in sorted(rows):
    if not v.startswith("kit_safety_"):
        continue
    runs = rows[v]
    crashes = sum(1 for _, rc, _ in runs if rc in (139, 134))
    other = sum(1 for _, rc, _ in runs if rc not in (0, 139, 134))
    dur = np.median([d for _, _, d in runs])
    times, over50, over100, nframes, releases, starts, devices = [], [], [], [], [], 0, 0
    for run, rc, _ in runs:
        for log in glob.glob(os.path.join(root, v, f"run{run}", "*_features.log")):
            ft = []
            for line in open(log, errors="replace"):
                m = frame_re.search(line)
                if m:
                    ft.append(float(m.group(2)) + float(m.group(3)) + float(m.group(4)))
                m = release_re.search(line)
                if m:
                    releases.append(float(m.group(1)))
                if device_re.search(line):
                    devices += 1
            if not ft:
                continue
            starts += 1
            nframes.append(len(ft))
            first = np.array(ft[:300])
            times.extend(first.tolist())
            over50.append(int((first > 50).sum()))
            over100.append(int((first > 100).sum()))
    t = np.array(times) if times else np.zeros(1)
    rel = f"{np.median(releases):.1f} (released in {len(releases)} of {devices} devices)" if releases else f"- (0 of {devices} devices)"
    print(f"{v:20} {len(runs):4}  {crashes:7}  {other:5}  {dur:10.0f} s  {devices:7}  {np.median(nframes) if nframes else 0:12.0f}  "
          f"{np.percentile(t, 50):6.1f}/{np.percentile(t, 95):6.1f}/{np.percentile(t, 99):6.1f}/{t.max():7.1f}   "
          f"{np.mean(over50) if over50 else 0:5.1f}  {np.mean(over100) if over100 else 0:6.1f}                          {rel}")
