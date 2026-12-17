#!/usr/bin/env python3
"""Heuristic scan for in-place read/write hazards in compute shaders (stage 5 audit).

For every RWTexture2D / RWTexture2DArray / RWStructuredBuffer declared in the shader
sources, list the reads `Name[expr]` (and imageLoad(Name, expr)) whose index expression is
not an obvious "own pixel" variable, in files that also write the same resource. A hit is
a candidate only: the read may happen in a different dispatch than the write, or the
written texel may be the same one. Every candidate is reviewed by hand.
Usage: rw_neighbor_read_scan.py <shader dir>
"""
import os
import re
import sys

OWN = {"pixelCoordinate", "thread_id", "threadId", "ipos", "pixelPos", "pixel", "coord", "dispatchThreadId",
       "dispatchThreadID", "DTid", "id", "pos", "launchIndex", "compactedCoordinate", "uint2(pixelCoordinate)",
       "ivec2(pixelCoordinate)", "int2(pixelCoordinate)", "threadIndex", "idx", "i", "index"}

root = sys.argv[1]
decl = re.compile(r"\b(RWTexture2D(?:Array)?|RWStructuredBuffer|RWBuffer)\s*<[^>]*>\s+(\w+)\s*;")
files = {}
for dp, _, fs in os.walk(root):
    for f in fs:
        if f.endswith((".slang", ".slangh", ".h", ".hlsl")):
            p = os.path.join(dp, f)
            files[p] = open(p, errors="replace").read()

names = set()
for t in files.values():
    for m in decl.finditer(t):
        names.add(m.group(2))

def strip_comments(t):
    t = re.sub(r"//[^\n]*", "", t)
    return re.sub(r"/\*.*?\*/", "", t, flags=re.S)

hits = []
for p, t in files.items():
    t = strip_comments(t)
    for n in names:
        writes = re.findall(rf"\b{n}\s*\[[^\]]+\]\s*(?:=[^=]|\+=|-=|\*=)", t) + re.findall(rf"imageStore\s*\(\s*{n}\b", t) \
            + re.findall(rf"Interlocked\w+\s*\(\s*{n}\s*\[", t)
        if not writes:
            continue
        for m in re.finditer(rf"\b{n}\s*\[([^\]]+)\]", t):
            after = t[m.end():m.end() + 3]
            if re.match(r"\s*=[^=]", after) or re.match(r"\s*[+\-*/]=", after):
                continue  # a write
            expr = m.group(1).strip()
            if expr in OWN:
                continue
            line = t[:m.start()].count("\n") + 1
            hits.append((os.path.relpath(p, root), line, n, expr))
        for m in re.finditer(rf"imageLoad\s*\(\s*{n}\s*,\s*([^)]+)\)", t):
            expr = m.group(1).strip()
            if expr in OWN:
                continue
            line = t[:m.start()].count("\n") + 1
            hits.append((os.path.relpath(p, root), line, n, expr))

for h in sorted(set(hits)):
    print(f"{h[0]}:{h[1]}  {h[2]}[{h[3]}]")
print(f"# {len(set(hits))} candidate reads", file=sys.stderr)
