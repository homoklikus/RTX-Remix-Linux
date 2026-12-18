#!/usr/bin/env python3
"""Growth per phase of the Toolkit memory soak (tools/tests/run_memory_soak.sh).

For each phase (work, reopen, switch): duration, RSS and heap at start and end, linear slope of RSS
and heap over time (MB per hour, least squares over the samples of the phase after its first
5 minutes), slope of the second half of the phase against the first half (plateau check: a much
smaller second-half slope means it levels off), and growth per reopen / switch.
Usage: memory_soak_stats.py <soak dir>
"""
import os
import re
import sys

import numpy as np

d = sys.argv[1]
rows = []
for line in open(os.path.join(d, "soak.txt")):
    kv = dict(re.findall(r"(\w+)=(\S+)", line))
    if "rss_kb" in kv and kv["rss_kb"] not in ("None", ""):
        rows.append({"t": float(kv["t"]), "phase": kv["phase"], "rss": float(kv["rss_kb"]) / 1024,
                     "heap": float(kv["heap_kb"]) / 1024, "reopens": int(kv["reopens"]), "switches": int(kv["switches"]),
                     "fds": int(kv["fds"]), "threads": int(kv["threads"] or 0)})


def slope(t, y):
    if len(t) < 3:
        return float("nan")
    return float(np.polyfit(np.array(t) / 3600.0, y, 1)[0])


print(f"samples: {len(rows)}, total {rows[-1]['t'] / 3600:.2f} h" if rows else "no samples")
print("phase    minutes  RSS start->end MB   heap start->end MB   RSS MB/h  heap MB/h  RSS MB/h 1st/2nd half   per event MB (RSS)  fds  threads")
for ph in ("work", "reopen", "switch"):
    r = [x for x in rows if x["phase"] == ph]
    if len(r) < 4:
        continue
    t0 = r[0]["t"]
    rr = [x for x in r if x["t"] - t0 >= 300] or r
    t = [x["t"] for x in rr]
    rs = slope(t, [x["rss"] for x in rr]); hs = slope(t, [x["heap"] for x in rr])
    half = len(rr) // 2
    s1 = slope(t[:half], [x["rss"] for x in rr[:half]]); s2 = slope(t[half:], [x["rss"] for x in rr[half:]])
    ev = ""
    key = {"reopen": "reopens", "switch": "switches"}.get(ph)
    if key:
        n = r[-1][key] - r[0][key]
        if n > 0:
            ev = f"{(r[-1]['rss'] - r[0]['rss']) / n:8.1f} ({n} events)"
    print(f"{ph:7} {(r[-1]['t'] - t0) / 60:8.1f}  {r[0]['rss']:7.0f} -> {r[-1]['rss']:7.0f}   {r[0]['heap']:7.0f} -> {r[-1]['heap']:7.0f}   "
          f"{rs:8.1f}  {hs:8.1f}   {s1:8.1f} / {s2:8.1f}       {ev:20}  {r[0]['fds']}->{r[-1]['fds']}  {r[0]['threads']}->{r[-1]['threads']}")
gpu = os.path.join(d, "gpu.csv")
if os.path.exists(gpu):
    g = [l.strip().split(",") for l in open(gpu).readlines()[1:]]
    g = [(float(a), float(c)) for a, _, c in g if c]
    if g:
        print(f"GPU memory of the Kit process: start {g[0][1]:.0f} MiB, max {max(v for _, v in g):.0f} MiB, end {g[-1][1]:.0f} MiB")
