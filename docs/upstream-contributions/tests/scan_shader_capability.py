#!/usr/bin/env python3
"""Check compiled RTX SPIR-V for SPIR-V Capability DrawParameters (4427).

Used as evidence for D3D9DeviceEx::GetDeviceFeatures missing
VkPhysicalDeviceVulkan11Features::shaderDrawParameters: the Remix sky/dust
vertex shaders are compiled with CapabilityDrawParameters, while D3D9 enables
only features listed in GetDeviceFeatures.

Usage: python3 scan_shader_capability.py <shader-dir>
"""
import glob
import os
import struct
import sys

CAP_DRAW_PARAMETERS = 4427

def capabilities(path):
    data = open(path, "rb").read()
    if len(data) < 20 or struct.unpack_from("<I", data, 0)[0] != 0x07230203:
        return set()
    caps = set()
    off = 20
    while off + 4 <= len(data):
        word, = struct.unpack_from("<I", data, off)
        wc, op = word >> 16, word & 0xFFFF
        if wc == 0:
            break
        if op == 17:  # OpCapability
            caps.add(struct.unpack_from("<I", data, off + 4)[0])
        off += wc * 4
    return caps

root = sys.argv[1] if len(sys.argv) > 1 else ".data/native/dxvk-shaders"
hits = []
for path in sorted(glob.glob(os.path.join(root, "**", "*.spv"), recursive=True)):
    if CAP_DRAW_PARAMETERS in capabilities(path):
        hits.append(path)
print("SPIR-V modules declaring CapabilityDrawParameters:", len(hits))
for h in hits:
    print(" ", os.path.relpath(h, root))
sys.exit(0 if hits else 1)
