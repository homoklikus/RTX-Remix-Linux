#!/usr/bin/env python3
"""Owners of the live allocations that grow between two alloc_tracker dumps (stage 6 memory study).

Reads two dumps of tools/diag/alloc_tracker.cpp written by one process (stack ids are stable
within a process), takes the growth of live bytes per call stack, and groups it by
  - the first frame outside the NVIDIA driver libraries and libc/libstdc++ (the caller that asked
    the driver, resolved to function/file:line with addr2line on the executable), and
  - the innermost driver library.
Usage: alloc_growth_owners.py <earlier dump> <later dump> <executable> [cycles between dumps]
"""
import collections
import re
import subprocess
import sys

early, late, exe = sys.argv[1:4]
cycles = float(sys.argv[4]) if len(sys.argv) > 4 else 1.0


def parse(path):
    stacks, cur = {}, None
    for line in open(path, errors="replace"):
        m = re.match(r"STACK id=(\d+) live_bytes=(-?\d+) live_count=(-?\d+) total_allocs=(\d+)", line)
        if m:
            cur = int(m.group(1))
            stacks[cur] = {"bytes": int(m.group(2)), "count": int(m.group(3)), "frames": []}
        elif cur is not None and line.startswith("  "):
            stacks[cur]["frames"].append(line.strip())
    return stacks


a, b = parse(early), parse(late)
growth = []
for sid, s in b.items():
    d = s["bytes"] - a.get(sid, {"bytes": 0})["bytes"]
    if d != 0:
        growth.append((d, s["count"] - a.get(sid, {"count": 0})["count"], sid, s["frames"]))
total = sum(g[0] for g in growth)
skip = re.compile(r"libnvidia-|libc\.so|libstdc\+\+|libgcc|ld-linux|alloc_tracker|libvulkan\.so|libcuda|libnvoptix")
driver = re.compile(r"(libnvidia-[a-z]+|libcuda)")

offsets = {}
for g in growth:
    for fr in g[3]:
        m = re.match(r"(\S+)\+0x([0-9a-f]+)", fr)
        if m and m.group(1) == exe:
            offsets[m.group(2)] = None
if offsets:
    keys = list(offsets)
    out = subprocess.run(["addr2line", "-f", "-C", "-i", "-e", exe] + ["0x" + k for k in keys],
                         capture_output=True, text=True).stdout.split("\n")
    # with -i an address can print several (function, file) pairs; keep the outermost by
    # resolving one address at a time instead when counts do not match
    if len(out) - 1 != 2 * len(keys):
        for k in keys:
            r = subprocess.run(["addr2line", "-f", "-C", "-e", exe, "0x" + k], capture_output=True, text=True).stdout.split("\n")
            offsets[k] = f"{r[0]} ({r[1].split('/')[-1]})" if len(r) > 1 else k
    else:
        for i, k in enumerate(keys):
            offsets[k] = f"{out[2 * i]} ({out[2 * i + 1].split('/')[-1]})"


def caller(frames, depth=3):
    names = []
    for fr in frames:
        if skip.search(fr):
            continue
        m = re.match(r"(\S+)\+0x([0-9a-f]+)", fr)
        if m and m.group(1) == exe:
            names.append(offsets.get(m.group(2)) or fr)
        else:
            names.append(fr.split("/")[-1])
        if len(names) >= depth:
            break
    return " <- ".join(names) if names else "(only driver/libc frames in the recorded stack)"


def lib(frames):
    for fr in frames:
        m = driver.search(fr)
        if m:
            return m.group(1)
    return "(no driver library)"


by_caller, by_lib = collections.Counter(), collections.Counter()
for d, c, sid, fr in growth:
    by_caller[caller(fr)] += d
    by_lib[lib(fr)] += d
print(f"live bytes growth {total / 1024:.0f} kB ({total / 1024 / cycles:.1f} kB per cycle over {cycles:g} cycles), {len(growth)} stacks")
print("\nby driver library (innermost):")
for k, v in by_lib.most_common(10):
    print(f"  {v / 1024:10.0f} kB  {v / total * 100 if total else 0:5.1f} %  {k}")
print("\nby first callers outside the driver (up to 3 frames):")
for k, v in by_caller.most_common(15):
    print(f"  {v / 1024:10.0f} kB  {v / total * 100 if total else 0:5.1f} %  {k}")
print("\nlargest growing stacks:")
for d, c, sid, fr in sorted(growth, reverse=True)[:8]:
    print(f"  stack {sid}: +{d / 1024:.0f} kB, +{c} blocks; caller {caller(fr, 6)}")
