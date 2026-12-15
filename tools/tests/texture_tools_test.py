"""Test integracyjny natywnych narzędzi tekstur w Toolkicie (Linux).

Sprawdza fallback `omni.flux.nvtt.core.library` na `rtx_texconv` (BC4/BC5/BC7),
nagłówki DDS, wykrywanie EXR/linear, jawne błędy BC6H/OpenEXR na Linuksie.

Uruchomienie:
    tools/run-toolkit.sh --headless --no-window \
        --exec "/tmp/opencode/rtx-remix-root/tools/tests/texture_tools_test.py"
"""

import asyncio
import pathlib
import struct
import tempfile
import zlib

from omni.flux.nvtt.core import (
    BlockFormat,
    DxgiFormat,
    MipmapFilter,
    NvttUnavailableError,
    convert_to_openexr,
    encode_dds,
    is_available,
    is_dds,
    is_linear_image,
    is_openexr,
    read_dds_format,
    read_linear_image,
    write_openexr,
)
from omni.flux.nvtt.core import library


def _png_chunk(kind: bytes, data: bytes) -> bytes:
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)


def write_png(path: pathlib.Path, width: int = 8, height: int = 8) -> None:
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
    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    path.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + _png_chunk(b"IHDR", header)
        + _png_chunk(b"IDAT", zlib.compress(b"".join(rows)))
        + _png_chunk(b"IEND", b"")
    )


async def main() -> None:
    problems: list[str] = []
    if not is_available():
        problems.append("is_available() zwraca False mimo zainstalowanego rtx_texconv")
    native = library._find_native_texconv()
    print(f"PROBE rtx_texconv: {native}")

    with tempfile.TemporaryDirectory(prefix="rtx_nvtt_test_") as tmp:
        root = pathlib.Path(tmp)
        source = root / "input.png"
        write_png(source)

        for block_format, dxgi in (
            (BlockFormat.BC4, DxgiFormat.BC4_UNORM),
            (BlockFormat.BC5, DxgiFormat.BC5_UNORM),
            (BlockFormat.BC7, DxgiFormat.BC7_UNORM),
        ):
            dest = root / f"{block_format.name}.dds"
            try:
                encode_dds(source, dest, block_format=block_format, gamma_encoded=True,
                           mip_filter=MipmapFilter.BOX)
                if not is_dds(dest):
                    problems.append(f"{block_format.name}: brak naglowka DDS")
                if read_dds_format(dest) != dxgi:
                    problems.append(f"{block_format.name}: DXGI {read_dds_format(dest)} != {dxgi}")
                mips = struct.unpack_from("<I", dest.read_bytes(), 28)[0]
                if mips != 4:
                    problems.append(f"{block_format.name}: oczekiwano 4 mipmap, jest {mips}")
            except Exception as exc:  # noqa: BLE001 - test ma raportowac kazdy blad
                problems.append(f"{block_format.name}: wyjatek {exc!r}")

        # Mipmapy sRGB musza roznic sie od mipmap bez korekcji gamma.
        gamma_dest = root / "gamma_rgba.dds"
        linear_dest = root / "gamma_rgba_no.dds"
        encode_dds(source, gamma_dest, block_format=BlockFormat.BC7, gamma_encoded=True,
                   mip_filter=MipmapFilter.BOX)
        encode_dds(source, linear_dest, block_format=BlockFormat.BC7, gamma_encoded=False,
                   mip_filter=MipmapFilter.BOX)
        if gamma_dest.read_bytes()[148:] == linear_dest.read_bytes()[148:]:
            problems.append("BC7 sRGB/linear nie rozni sie dla gradientu")

        # BC6H nie jest obslugiwany natywnie: musi byc jawny blad, bez atrapy.
        try:
            encode_dds(source, root / "bc6h.dds", block_format=BlockFormat.BC6H_UF16,
                       gamma_encoded=False)
            problems.append("BC6H_UF16 powinien zglosic RuntimeError")
        except RuntimeError as exc:
            if "BC6H_UF16" not in str(exc):
                problems.append(f"BC6H blad bez przyczyny: {exc}")
        except Exception as exc:  # noqa: BLE001
            problems.append(f"BC6H zglosil zly typ wyjatku: {exc!r}")

        # Naglowki EXR/HDR/BC6H i jawne bledy operacji EXR na Linuksie.
        exr = root / "magic.exr"
        exr.write_bytes(b"\x76\x2f\x31\x01" + b"\x00" * 16)
        hdr = root / "magic.hdr"
        hdr.write_bytes(b"#?RADIANCE\n")
        bc6h = root / "fake_bc6h.dds"
        # Minimalny naglowek DDS DX10 z DXGI_FORMAT_BC6H_UF16 (95).
        header = bytearray(148)
        header[0:4] = b"DDS "
        struct.pack_into("<II", header, 12, 4, 4)
        header[84:88] = b"DX10"
        struct.pack_into("<I", header, 128, int(DxgiFormat.BC6H_UF16))
        bc6h.write_bytes(bytes(header))
        if not is_openexr(exr) or not is_linear_image(exr):
            problems.append("is_openexr/is_linear_image nie rozpoznaje EXR")
        if not is_linear_image(hdr):
            problems.append("is_linear_image nie rozpoznaje Radiance HDR")
        if not is_linear_image(bc6h):
            problems.append("is_linear_image nie rozpoznaje DDS BC6H")
        if is_linear_image(source):
            problems.append("is_linear_image blednie uznaje PNG za liniowy")

        try:
            convert_to_openexr(source, root / "out.exr", lambda pixels: None)
            problems.append("convert_to_openexr powinien byc niedostepny na Linuksie")
        except NvttUnavailableError as exc:
            if "rtx_texconv" not in str(exc):
                problems.append(f"blad convert_to_openexr bez przyczyny: {exc}")
        except Exception as exc:  # noqa: BLE001
            problems.append(f"convert_to_openexr zglosil zly wyjatek: {exc!r}")

        for operation in (
            lambda: read_linear_image(exr),
            lambda: write_openexr(root / "write.exr", __import__("numpy").zeros((2, 2, 4), dtype="float32")),
        ):
            try:
                operation()
                problems.append("operacja EXR powinna byc niedostepna na Linuksie")
            except NvttUnavailableError:
                pass

    if problems:
        for problem in problems:
            print("PROBE FAIL:", problem)
    else:
        print("PROBE PASS: natywne narzedzia tekstur (BC4/BC5/BC7/DDS/KMG, fallback Toolkita) dzialaja")
    import omni.kit.app
    omni.kit.app.get_app().post_quit(1 if problems else 0)


asyncio.ensure_future(main())
