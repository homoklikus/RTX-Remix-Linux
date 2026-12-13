#!/usr/bin/env python3
"""Pakuje pliki do kontenera `.usdg` w formacie RTX Remix.

Format jest zdefiniowany w `sources/dxvk-remix/src/usd-plugins/usdg/include/
rtx_asset_package.h` (klasa `dxvk::AssetPackage`):

    nagłówek (16 B): magic 0xbaadd00d, wersja 2, offset słownika (uint64)
    dane blobów (wyrównane do 4 B)
    słownik: uint16 liczba assetów, uint16 liczba blobów,
             AssetDesc[20 B] * n, BlobDesc[16 B] * m, nazwy (C-string) * n

Asset typu RAW_FILE przechowuje cały plik w jednym blobie wolumenu 0
(wolumen 0 to sam plik pakietu). Taki format odczytuje oryginalny plugin
`usdg.so` (SdfFileFormat + ArPackageResolver).

Użycie:
    python3 tools/usdg/pack_usdg.py --output plik.usdg \
        --add main.usda=sciezka/main.usda \
        --add textures/albedo.png=sciezka/albedo.png
"""

from __future__ import annotations

import argparse
import struct
import sys
import zlib
from pathlib import Path

MAGIC = 0xBAADD00D
VERSION = 2
ALIGNMENT = 4
TYPE_RAW_FILE = 6


def pack(entries: list[tuple[str, Path]]) -> bytes:
    """Zwraca bajty pakietu dla listy (nazwa_w_pakiecie, plik)."""
    header_size = struct.calcsize("<IIQ")
    body = bytearray(b"\x00" * header_size)
    asset_descs = bytearray()
    blob_descs = bytearray()
    names = bytearray()

    for index, (name, path) in enumerate(entries):
        data = path.read_bytes()
        while len(body) % ALIGNMENT:
            body.append(0)
        offset = len(body)
        body.extend(data)

        # AssetDesc: uint16 unused, uint8 type, uint8 format, uint32 size,
        # uint16 depth, numMips, numTailMips, arraySize, baseBlobIdx, tailBlobIdx
        asset_descs.extend(
            struct.pack("<HBB I HHHH HH", 0, TYPE_RAW_FILE, 0, len(data), 0, 0, 0, 0, index, 0)
        )
        # BlobDesc: offset:40, compression:4, volume:4, flags:8, size:u32, crc32:u32
        packed_offset = offset | (0 << 40) | (0 << 44) | (0 << 48)
        blob_descs.extend(struct.pack("<QII", packed_offset, len(data), zlib.crc32(data) & 0xFFFFFFFF))
        names.extend(name.encode("utf-8") + b"\x00")

    dict_offset = len(body)
    body.extend(struct.pack("<HH", len(entries), len(entries)))
    body.extend(asset_descs)
    body.extend(blob_descs)
    body.extend(names)

    struct.pack_into("<IIQ", body, 0, MAGIC, VERSION, dict_offset)
    return bytes(body)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Tworzy kontener USDG (RTX Remix).")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument(
        "--add",
        action="append",
        default=[],
        metavar="NAZWA=PLIK",
        help="Dodaje plik pod podaną nazwą wewnątrz pakietu.",
    )
    args = parser.parse_args(argv)

    entries: list[tuple[str, Path]] = []
    for item in args.add:
        if "=" not in item:
            parser.error(f"Nieprawidłowy argument --add: {item}")
        name, path = item.split("=", 1)
        source = Path(path)
        if not source.is_file():
            parser.error(f"Brak pliku: {source}")
        entries.append((name, source))

    if not entries:
        parser.error("Pakiet musi zawierać co najmniej jeden plik.")

    data = pack(entries)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(data)
    print(f"Zapisano {args.output} ({len(data)} B, {len(entries)} assetów)")
    for name, path in entries:
        print(f"  {name} <- {path} ({path.stat().st_size} B)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
