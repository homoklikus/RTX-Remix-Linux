"""Test integracyjny natywnych narzędzi tekstur w Toolkicie (Linux).

Sprawdza fallback `omni.flux.nvtt.core.library` na `rtx_texconv` (BC4/BC5/BC7),
nagłówki DDS, wykrywanie EXR/linear, BC6H (rtx_bc6h) oraz OpenEXR/HDR przez
systemowy FreeImage na Linuksie.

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

        # BC6H_UF16 (skybox): natywny rtx_bc6h (kodek BC6H z DirectXTex).
        bc6h_png = root / "bc6h_png.dds"
        try:
            encode_dds(source, bc6h_png, block_format=BlockFormat.BC6H_UF16, gamma_encoded=False)
            if read_dds_format(bc6h_png) != DxgiFormat.BC6H_UF16:
                problems.append(f"BC6H z PNG: DXGI {read_dds_format(bc6h_png)} != 95")
            if struct.unpack_from("<I", bc6h_png.read_bytes(), 28)[0] != 4:
                problems.append("BC6H z PNG: oczekiwano 4 mipmap")
        except Exception as exc:  # noqa: BLE001
            problems.append(f"BC6H z PNG: wyjatek {exc!r}")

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

        # OpenEXR/Radiance HDR przez systemowy FreeImage (libfreeimage3 z OpenEXR).
        import numpy as np
        hdr_pixels = np.zeros((16, 32, 4), dtype=np.float32)
        hdr_pixels[..., 0] = np.linspace(0.0, 40.0, 32, dtype=np.float32)[None, :]
        hdr_pixels[..., 1] = np.linspace(0.0, 1.0, 16, dtype=np.float32)[:, None]
        hdr_pixels[..., 2] = 0.25
        hdr_pixels[..., 3] = 1.0
        hdr_exr = root / "hdr.exr"
        try:
            write_openexr(hdr_exr, hdr_pixels)
            if not is_openexr(hdr_exr):
                problems.append("write_openexr: brak naglowka OpenEXR")
            back = read_linear_image(hdr_exr)
            if back is None or back.shape != hdr_pixels.shape or not np.array_equal(back, hdr_pixels):
                problems.append("OpenEXR: odczyt rozni sie od zapisu (oczekiwano wartosci dokladnych)")
            if read_linear_image(source) is not None:
                problems.append("read_linear_image zwrocil dane dla PNG")

            seen = {}

            def _edit(pixels):
                seen["shape"] = pixels.shape
                pixels[..., 0] = 0.5
            converted = root / "png_to.exr"
            convert_to_openexr(source, converted, _edit)
            data = read_linear_image(converted)
            if seen.get("shape") != (8, 8, 4) or data is None or not np.allclose(data[..., 0], 0.5):
                problems.append("convert_to_openexr nie zapisal zmienionych pikseli")

            # EXR -> BC6H (wartosci HDR zachowane) i EXR -> BC7 (sRGB).
            bc6h_exr = root / "bc6h_exr.dds"
            encode_dds(hdr_exr, bc6h_exr, block_format=BlockFormat.BC6H_UF16, gamma_encoded=False)
            if read_dds_format(bc6h_exr) != DxgiFormat.BC6H_UF16:
                problems.append("BC6H z EXR: zly format DXGI")
            bc7_exr = root / "bc7_exr.dds"
            encode_dds(hdr_exr, bc7_exr, block_format=BlockFormat.BC7, gamma_encoded=True)
            if read_dds_format(bc7_exr) != DxgiFormat.BC7_UNORM:
                problems.append("BC7 z EXR: zly format DXGI")
        except Exception as exc:  # noqa: BLE001
            problems.append(f"OpenEXR/BC6H: wyjatek {exc!r}")

    if problems:
        for problem in problems:
            print("PROBE FAIL:", problem)
    else:
        print("PROBE PASS: natywne narzedzia tekstur (BC4/BC5/BC6H/BC7, OpenEXR/HDR, fallback Toolkita) dzialaja")
    import omni.kit.app
    omni.kit.app.get_app().post_quit(1 if problems else 0)


asyncio.ensure_future(main())
