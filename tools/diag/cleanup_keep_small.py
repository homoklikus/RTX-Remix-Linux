#!/usr/bin/env python3
"""Removes approved directories under .data, keeping their small text results first.

For every target: files up to 1 MiB with a text extension (logs, tables, summaries, scripts)
are copied to .data/cleanup-20261218/kept/<relative path>; then the target is removed and
its size and number of kept files are appended to .data/cleanup-20261218/MANIFEST.txt.
Usage: cleanup_keep_small.py <.data dir> <relative target> ...
"""
import os
import shutil
import subprocess
import sys

data = os.path.abspath(sys.argv[1])
keep_root = os.path.join(data, "cleanup-20261218", "kept")
manifest = os.path.join(data, "cleanup-20261218", "MANIFEST.txt")
EXT = {".log", ".txt", ".json", ".tsv", ".csv", ".md", ".py", ".sh", ".out", ".xml", ".ini", ".conf"}
for rel in sys.argv[2:]:
    src = os.path.join(data, rel)
    if not os.path.realpath(src).startswith(data + os.sep) or not os.path.isdir(src) or os.path.islink(src):
        print(f"skip {rel}: not a directory inside .data")
        continue
    size = subprocess.run(["du", "-sh", src], capture_output=True, text=True).stdout.split("\t")[0]
    kept = 0
    for dirpath, _, files in os.walk(src):
        for f in files:
            p = os.path.join(dirpath, f)
            if os.path.islink(p) or os.path.splitext(f)[1].lower() not in EXT:
                continue
            try:
                if os.path.getsize(p) > 1024 * 1024:
                    continue
            except OSError:
                continue
            dst = os.path.join(keep_root, os.path.relpath(p, data))
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy2(p, dst)
            kept += 1
    shutil.rmtree(src)
    with open(manifest, "a") as m:
        m.write(f"  {rel} {size} (zachowane pliki tekstowe: {kept}, w cleanup-20261218/kept/{rel})\n")
    print(f"removed {rel} {size}, kept {kept} small files")
