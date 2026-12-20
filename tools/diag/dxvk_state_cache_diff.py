#!/usr/bin/env python3
"""Compare two DXVK state cache files (format v8+, dxvk-remix version 12): which entries the newer
file adds, and whether they come from new shaders (unknown shader keys) or from new pipeline state
for already known shaders.
Usage: dxvk_state_cache_diff.py <older.dxvk-cache> <newer.dxvk-cache>
Entry layout (dxvk_state_cache.cpp readCacheEntry): 4-byte header (stageMask:8, entrySize:24),
20-byte SHA-1 of the data, data = one DxvkShaderKey per set stage bit (uint32 stage, 20-byte SHA-1),
then render pass format and pipeline state.
"""
import collections, struct, sys

def entries(path):
    b = open(path, "rb").read()
    assert b[:4] == b"DXVK", path
    ver = struct.unpack_from("<I", b, 4)[0]
    off, out = 12, []
    while off + 24 <= len(b):
        h = struct.unpack_from("<I", b, off)[0]
        mask, size = h & 0xFF, h >> 8
        data = b[off + 24: off + 24 + size]
        keys, p = [], 0
        for i in range(6):
            if mask & (1 << i):
                keys.append((i, data[p + 4: p + 24].hex())); p += 24
        out.append((mask, tuple(keys), data[p:]))
        off += 24 + size
    return ver, out

va, a = entries(sys.argv[1]); vb, b = entries(sys.argv[2])
sa = set(a)
new = [e for e in b if e not in sa]
dup = len(b) - len(set(b))
known_shaders = {k for e in a for k in e[1]}
print(f"older: version {va}, {len(a)} entries; newer: version {vb}, {len(b)} entries ({dup} exact duplicates)")
print(f"entries only in newer: {len(new)}")
kinds = collections.Counter()
for m, keys, state in new:
    unknown = [k for k in keys if k not in known_shaders]
    kinds["new shader key(s)" if unknown else "known shaders, new state"] += 1
for k, v in kinds.items():
    print(f"  {k}: {v}")
# For entries with known shaders, which part of the state differs from the closest older entry
by_keys = collections.defaultdict(list)
for m, keys, state in a:
    by_keys[keys].append(state)
diffpos = collections.Counter()
for m, keys, state in new:
    if keys in by_keys:
        ref = min(by_keys[keys], key=lambda s: sum(x != y for x, y in zip(s, state)) + abs(len(s) - len(state)))
        for i, (x, y) in enumerate(zip(ref, state)):
            if x != y:
                diffpos[i] += 1
print("byte offsets in the state that differ from the closest older entry (offset: count), top 15:")
print("  " + ", ".join(f"{o}:{c}" for o, c in diffpos.most_common(15)))
same_keys_variants = collections.Counter(len(v) for v in by_keys.values())
print("older file: state variants per shader-key set (variants: sets):", dict(sorted(same_keys_variants.items())[:12]))
