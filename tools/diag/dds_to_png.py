#!/usr/bin/env python3
"""Reads an uncompressed DDS screenshot from the Remix runtime and writes a PNG.

Formats: DX10 header with DXGI R16G16B16A16_FLOAT (10), R32G32B32A32_FLOAT (2), R8G8B8A8_UNORM(_SRGB)
(28/29), B8G8R8A8_UNORM(_SRGB) (87/91), R11G11B10_FLOAT is not handled; legacy headers through Pillow.
Float data is clamped to [0, 1] and written with the sRGB curve (the runtime's post-tonemapping
screenshots are linear). Usage: dds_to_png.py in.dds out.png
"""
import struct
import sys

import numpy as np
from PIL import Image

FLOAT_FORMATS = {10: np.float16, 2: np.float32}
# Not DXGI: some writers use the D3DFMT number in the legacy FourCC slot.
LEGACY_FOURCC = {113: np.float16, 116: np.float32}


def srgb(x: np.ndarray) -> np.ndarray:
    x = np.clip(x, 0.0, 1.0)
    return np.where(x <= 0.0031308, 12.92 * x, 1.055 * np.power(x, 1 / 2.4) - 0.055)


def read(path: str) -> np.ndarray:
    data = open(path, "rb").read()
    if data[:4] != b"DDS ":
        raise ValueError("not a DDS file")
    height, width = struct.unpack_from("<II", data, 12)
    pf_flags, fourcc = struct.unpack_from("<I4s", data, 80)
    offset = 128
    dtype = None
    if fourcc == b"DX10":
        dxgi = struct.unpack_from("<I", data, 128)[0]
        offset = 148
        if dxgi in FLOAT_FORMATS:
            dtype = FLOAT_FORMATS[dxgi]
        elif dxgi in (28, 29, 87, 91):
            a = np.frombuffer(data, np.uint8, width * height * 4, offset).reshape(height, width, 4)
            return (a[..., [2, 1, 0]] if dxgi in (87, 91) else a[..., :3]).copy()
        else:
            raise NotImplementedError(f"DXGI format {dxgi}")
    elif pf_flags & 0x4 and struct.unpack("<I", fourcc)[0] in LEGACY_FOURCC:
        dtype = LEGACY_FOURCC[struct.unpack("<I", fourcc)[0]]
    if dtype is None:
        return np.asarray(Image.open(path).convert("RGB"))
    a = np.frombuffer(data, dtype, width * height * 4, offset).reshape(height, width, 4).astype(np.float32)
    return (srgb(a[..., :3]) * 255.0 + 0.5).astype(np.uint8)


if __name__ == "__main__":
    Image.fromarray(read(sys.argv[1])).save(sys.argv[2])
