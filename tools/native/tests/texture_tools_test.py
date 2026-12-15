#!/usr/bin/env python3
"""Test natywnego konwertera tekstur rtx_texconv (BC4/BC5/BC7/RGBA8/DDS/KMG).

Sprawdza naglowki DDS DX10 i KMG, mipmapy, sRGB/linear, --normal, wejscie
DDS/KMG, filtrowanie mipmap oraz jawne bledy dla nieobslugiwanych opcji.
Uruchomienie:
    python3 tools/native/tests/texture_tools_test.py
"""

from __future__ import annotations

import os
import pathlib
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = pathlib.Path(__file__).resolve().parents[3]
BIN = pathlib.Path(os.environ.get("RTX_TEXCONV", ROOT / ".data/native/dxvk-core/rtx_texconv"))

DDS_MAGIC = b"DDS "
KMG_MAGIC = bytes([0xAB, 0x4B, 0x49, 0x4D, 0x20, 0x31, 0x31, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A])


def _png_chunk(kind: bytes, data: bytes) -> bytes:
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)


def write_png(path: pathlib.Path, width: int, height: int) -> None:
    rows = []
    for y in range(height):
        row = bytearray([0])
        for x in range(width):
            row += bytes([
                int(255 * x / max(width - 1, 1)),
                int(255 * y / max(height - 1, 1)),
                128,
                255,
            ])
        rows.append(bytes(row))
    raw = b"".join(rows)
    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    path.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + _png_chunk(b"IHDR", header)
        + _png_chunk(b"IDAT", zlib.compress(raw))
        + _png_chunk(b"IEND", b"")
    )


def parse_dds(path: pathlib.Path) -> dict:
    data = path.read_bytes()
    if len(data) < 148 or data[:4] != DDS_MAGIC:
        raise AssertionError(f"{path.name}: brak naglowka DDS")
    height, width = struct.unpack_from("<II", data, 12)
    mip_count = struct.unpack_from("<I", data, 28)[0]
    fourcc = data[84:88]
    if fourcc != b"DX10":
        raise AssertionError(f"{path.name}: oczekiwano naglowka DX10, jest {fourcc!r}")
    dxgi = struct.unpack_from("<I", data, 128)[0]
    return {
        "width": width,
        "height": height,
        "mips": mip_count,
        "dxgi": dxgi,
        "size": len(data),
        "data": data,
    }


def parse_kmg(path: pathlib.Path) -> dict:
    data = path.read_bytes()
    if len(data) < 76 or data[:12] != KMG_MAGIC:
        raise AssertionError(f"{path.name}: brak naglowka KMG")
    fmt = struct.unpack_from("<I", data, 16)[0]
    width, height, levels = struct.unpack_from("<III", data, 40)
    return {"width": width, "height": height, "levels": levels, "format": fmt, "size": len(data)}


def run(args: list[str], expect_ok: bool = True) -> subprocess.CompletedProcess:
    result = subprocess.run([str(BIN), *args], capture_output=True, text=True)
    if expect_ok and result.returncode != 0:
        raise AssertionError(f"rtx_texconv {args} zakonczyl sie {result.returncode}: {result.stdout}{result.stderr}")
    if not expect_ok and result.returncode == 0:
        raise AssertionError(f"rtx_texconv {args} powinien zakonczyc sie bledem")
    return result


def main() -> int:
    if not BIN.is_file():
        print(f"Brak rtx_texconv: {BIN}", file=sys.stderr)
        return 2
    problems: list[str] = []
    with tempfile.TemporaryDirectory(prefix="rtx_texconv_test_") as tmp:
        tmp_path = pathlib.Path(tmp)
        source = tmp_path / "input.png"
        write_png(source, 8, 8)
        npot_source = tmp_path / "npot.png"
        write_png(npot_source, 6, 4)

        expected_dxgi = {"bc4": 80, "bc5": 83, "bc7": 98}
        for fmt, dxgi in expected_dxgi.items():
            dest = tmp_path / f"{fmt}.dds"
            run([str(source), "-f", fmt, "--srgb", "-o", str(dest)])
            info = parse_dds(dest)
            if info["dxgi"] != dxgi:
                problems.append(f"{fmt}: DXGI {info['dxgi']} != {dxgi}")
            if info["width"] != 8 or info["height"] != 8:
                problems.append(f"{fmt}: zle wymiary {info['width']}x{info['height']}")
            if info["mips"] != 4:
                problems.append(f"{fmt}: oczekiwano 4 mipmap, jest {info['mips']}")

        rgba = tmp_path / "rgba8.dds"
        run([str(source), "-f", "rgba8", "--srgb", "-o", str(rgba)])
        info = parse_dds(rgba)
        if info["dxgi"] != 29:
            problems.append(f"rgba8 sRGB: DXGI {info['dxgi']} != 29")
        rgba_linear = tmp_path / "rgba8_linear.dds"
        run([str(source), "-f", "rgba8", "--linear", "-o", str(rgba_linear)])
        if parse_dds(rgba_linear)["dxgi"] != 28:
            problems.append("rgba8 linear powinien miec DXGI 28")

        normal = tmp_path / "normal.dds"
        normal_run = run([str(source), "-f", "bc5", "--normal", "-o", str(normal)])
        if parse_dds(normal)["dxgi"] != 83:
            problems.append("normal: DXGI != 83")
        if "sRGB=tak" in normal_run.stdout:
            problems.append("normal: --normal nie powinien ustawiac sRGB")

        no_gamma = tmp_path / "no_gamma.dds"
        gamma = tmp_path / "gamma.dds"
        run([str(source), "-f", "rgba8", "--srgb", "--gamma-correct-mipmaps", "-o", str(gamma)])
        run([str(source), "-f", "rgba8", "--srgb", "--no-mip-gamma-correct", "-o", str(no_gamma)])
        if parse_dds(gamma)["data"] == parse_dds(no_gamma)["data"]:
            problems.append("mipmapy sRGB z korekcja gamma i bez niej nie powinny byc identyczne")

        no_mips = tmp_path / "nomips.dds"
        run([str(source), "-f", "bc7", "--no-mips", "-o", str(no_mips)])
        if parse_dds(no_mips)["mips"] != 1:
            problems.append("--no-mips powinno zapisac 1 poziom")

        npot = tmp_path / "npot.dds"
        run([str(npot_source), "-f", "bc7", "-o", str(npot)])
        if parse_dds(npot)["mips"] != 3:
            problems.append("npot 6x4 powinno miec 3 poziomy mipmap")

        for filt in ("box", "triangle", "kaiser", "mitchell", "min", "max"):
            filtered = tmp_path / f"filter_{filt}.dds"
            run([str(source), "-f", "bc7", "--mip-filter", filt, "-o", str(filtered)])
            if parse_dds(filtered)["mips"] != 4:
                problems.append(f"filtr {filt}: zla liczba mipmap")

        kmg = tmp_path / "test.kmg"
        run([str(source), "-f", "kmg", "--srgb", "-o", str(kmg)])
        kmg_info = parse_kmg(kmg)
        if (kmg_info["width"], kmg_info["height"], kmg_info["levels"], kmg_info["format"]) != (8, 8, 1, 43):
            problems.append(f"KMG sRGB: zly naglowek {kmg_info}")

        bc7_dds = tmp_path / "bc7.dds"
        from_dds = tmp_path / "from_dds.kmg"
        run([str(bc7_dds), "-f", "kmg", "-o", str(from_dds)])
        if parse_kmg(from_dds)["width"] != 8:
            problems.append("konwersja DDS->KMG nie powiodla sie")

        from_kmg = tmp_path / "from_kmg.dds"
        run([str(kmg), "-f", "bc7", "--srgb", "-o", str(from_kmg)])
        if parse_dds(from_kmg)["dxgi"] != 98 or parse_dds(from_kmg)["mips"] != 4:
            problems.append("konwersja KMG->DDS BC7 nie powiodla sie")

        bad = run([str(source), "-f", "bc6h", "-o", str(tmp_path / "bad.dds")], expect_ok=False)
        if "nieznany format" not in (bad.stdout + bad.stderr).lower():
            problems.append(f"nieoczekiwany komunikat dla bc6h: {bad.stdout}{bad.stderr}")

    if problems:
        for problem in problems:
            print("FAIL:", problem)
        return 1
    print("PASS: rtx_texconv BC4/BC5/BC7/RGBA8/DDS/KMG, mipmapy, sRGB/linear i normalne dzialaja")
    return 0


if __name__ == "__main__":
    sys.exit(main())
