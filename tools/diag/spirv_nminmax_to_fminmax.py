#!/usr/bin/env python3
"""Rewrites GLSL.std.450 NMin/NMax (79/80) to FMin/FMax (37/40) in a SPIR-V module.

Diagnostic for the native Slang comparison (stage 5, section 8): public Slang 2026.24 lowers
HLSL min()/max() to NMin/NMax (NaN-aware, HLSL/DXIL semantics), NVIDIA's Slang fork emits
FMin/FMax. Swapping the instructions in the native module shows whether the image difference
comes from that semantic change. The two only differ when an operand is NaN.

Usage: spirv_nminmax_to_fminmax.py <in.spv> <out.spv>
"""
import struct
import sys

src, dst = sys.argv[1], sys.argv[2]
data = open(src, "rb").read()
words = list(struct.unpack("<%dI" % (len(data) // 4), data))
assert words[0] == 0x07230203, "not SPIR-V"
glsl_sets = set()
i = 5
changed = {79: 0, 80: 0}
while i < len(words):
    wc, op = words[i] >> 16, words[i] & 0xFFFF
    if wc == 0:
        raise SystemExit("bad word count at %d" % i)
    if op == 11:  # OpExtInstImport: result id, name
        name = struct.pack("<%dI" % (wc - 2), *words[i + 2:i + wc]).split(b"\0")[0]
        if name == b"GLSL.std.450":
            glsl_sets.add(words[i + 1])
    elif op == 12 and words[i + 3] in glsl_sets:  # OpExtInst: type, result, set, instruction
        if words[i + 4] == 79:
            words[i + 4] = 37; changed[79] += 1
        elif words[i + 4] == 80:
            words[i + 4] = 40; changed[80] += 1
    i += wc
open(dst, "wb").write(struct.pack("<%dI" % len(words), *words))
print("NMin->FMin %d, NMax->FMax %d" % (changed[79], changed[80]))
