#!/usr/bin/env python3
"""Generuje deterministyczne pliki DDS (z mipmapami) do testow RTX IO.

Formaty: R8G8B8A8_UNORM (naglowek DX10), BC1 (FourCC DXT1), BC7 (DX10)
oraz plik surowy (.bin) pakowany jako bufor. Zawartosc jest pseudolosowa
z czesciowa redundancja, zeby GDeflate faktycznie kompresowal.
"""
import random
import struct
import sys
from pathlib import Path

DDSD = 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000  # CAPS|HEIGHT|WIDTH|PIXELFORMAT|MIPMAPCOUNT
DDSCAPS = 0x1000 | 0x400000 | 0x8  # TEXTURE|MIPMAP|COMPLEX


def header(w, h, mips, fourcc, linear):
    pf = struct.pack("<II4sIIIII", 32, 0x4, fourcc, 0, 0, 0, 0, 0)
    hdr = struct.pack("<IIIIIII", 124, DDSD | 0x80000, h, w, linear, 0, mips)
    hdr += b"\0" * 44 + pf + struct.pack("<IIIII", DDSCAPS, 0, 0, 0, 0)
    return b"DDS " + hdr


def dx10(dxgi):
    return struct.pack("<IIIII", dxgi, 3, 0, 1, 0)


def levels(w, h):
    out = []
    while True:
        out.append((w, h))
        if w == 1 and h == 1:
            return out
        w, h = max(1, w // 2), max(1, h // 2)


def payload(rng, size):
    block = bytes(rng.getrandbits(8) for _ in range(256))
    data = bytearray()
    while len(data) < size:
        if rng.random() < 0.5:
            data += block
        else:
            data += bytes(rng.getrandbits(8) for _ in range(256))
    return bytes(data[:size])


def write(path, w, h, kind, rng):
    lv = levels(w, h)
    if kind == "rgba8":
        sizes = [a * b * 4 for a, b in lv]
        head = header(w, h, len(lv), b"DX10", sizes[0]) + dx10(28)
    elif kind == "bc1":
        sizes = [max(1, (a + 3) // 4) * max(1, (b + 3) // 4) * 8 for a, b in lv]
        head = header(w, h, len(lv), b"DXT1", sizes[0])
    elif kind == "bc7":
        sizes = [max(1, (a + 3) // 4) * max(1, (b + 3) // 4) * 16 for a, b in lv]
        head = header(w, h, len(lv), b"DX10", sizes[0]) + dx10(98)
    else:
        raise ValueError(kind)
    path.write_bytes(head + payload(rng, sum(sizes)))


def main(out_dir):
    out = Path(out_dir)
    (out / "textures" / "sub").mkdir(parents=True, exist_ok=True)
    rng = random.Random(20261215)
    write(out / "textures" / "albedo_rgba8.dds", 256, 128, "rgba8", rng)
    write(out / "textures" / "normal_bc1.dds", 512, 512, "bc1", rng)
    write(out / "textures" / "sub" / "rough_bc7.a.dds", 1024, 512, "bc7", rng)
    write(out / "textures" / "tiny_bc7.dds", 4, 4, "bc7", rng)
    (out / "textures" / "mesh_data.bin").write_bytes(payload(rng, 300000))
    if "--big" in sys.argv:
        # Bloby wielokawalkowe (porcje 4 MiB): dane slabo i dobrze kompresowalne.
        (out / "big").mkdir(exist_ok=True)
        (out / "big" / "random_20m.bin").write_bytes(rng.randbytes(20 * 1024 * 1024 + 12345))
        block = rng.randbytes(4096)
        (out / "big" / "repeat_67m.bin").write_bytes((block * (1025 * 16 + 1))[: 1025 * 65536 + 40])
    for p in sorted(out.rglob("*")):
        if p.is_file():
            print(p.relative_to(out), p.stat().st_size)


if __name__ == "__main__":
    main(sys.argv[1])
