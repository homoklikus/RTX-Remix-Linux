"""Test natywnego RTX IO w Toolkicie (Linux): lightspeed.trex.rtxio.core.

Kompresuje katalog z teksturami DDS do mod.pkg (RtxIoCore.compress_directory,
te same opcje co Toolkit Windows), rozpakowuje paczke (extract_packages) i
sprawdza, ze dane pikseli sa identyczne z wejsciem oraz ze sonda paczek
(find_rtxio_package_files / is_rtxio_package_file) rozpoznaje wynik.

Uruchomienie:
    tools/run-toolkit.sh --headless --no-window --exec "<projekt>/tools/tests/rtxio_toolkit_test.py"
"""

import asyncio
import pathlib
import shutil
import subprocess
import sys
import tempfile

import omni.kit.app
from lightspeed.trex.rtxio.core import RtxIoCore

FIXTURES = pathlib.Path(__file__).resolve().parent / "make_dds_fixtures.py"


def dds_body(data: bytes) -> bytes:
    if data[:4] != b"DDS ":
        return data
    return data[128 + (20 if data[84:88] == b"DX10" else 0):]


async def main() -> None:
    problems = []
    core = RtxIoCore()
    with tempfile.TemporaryDirectory(prefix="rtxio-kit-") as tmp:
        tmp = pathlib.Path(tmp)
        src = tmp / "src"
        subprocess.run(["python3", str(FIXTURES), str(src)], check=True, capture_output=True)
        # compress_directory pakuje tylko pliki .dds (tak jak w Toolkicie).
        (src / "textures" / "mesh_data.bin").unlink()
        inputs = {p.relative_to(src): p.read_bytes() for p in src.rglob("*.dds")}

        packager = core._find_packager_exe()  # noqa: SLF001
        extractor = core._find_extractor_exe()  # noqa: SLF001
        print(f"PROBE packager: {packager}")
        print(f"PROBE extractor: {extractor}")
        if sys.platform != "win32" and (packager is None or packager.suffix == ".exe"):
            problems.append("brak natywnego RtxIoResourcePackager")

        errors = await core.compress_directory(src)
        if errors:
            problems.append(f"compress_directory: {errors}")
        pkg = src / "mod.pkg"
        if not pkg.is_file() or not RtxIoCore.is_rtxio_package_file(pkg):
            problems.append("mod.pkg nie powstal albo nie jest paczka RTX IO")

        mod = tmp / "mod"
        mod.mkdir()
        if pkg.is_file():
            shutil.copy2(pkg, mod / "mod.pkg")
        found = RtxIoCore.find_rtxio_package_files(mod)
        print(f"PROBE package files: {[p.name for p in found]}")
        if [p.name for p in found] != ["mod.pkg"]:
            problems.append(f"find_rtxio_package_files: {found}")

        errors = await core.extract_packages(mod, force_overwrite=True)
        if errors:
            problems.append(f"extract_packages: {errors}")
        for rel, data in sorted(inputs.items()):
            out = mod / rel
            if not out.is_file():
                problems.append(f"brak rozpakowanego {rel}")
            elif dds_body(out.read_bytes()) != dds_body(data):
                problems.append(f"rozne dane pikseli {rel}")
            else:
                print(f"PROBE ok {rel} ({len(data)} B)")
    core.destroy()

    if problems:
        for problem in problems:
            print("PROBE FAIL:", problem)
    else:
        print(f"PROBE PASS: natywne RTX IO w Toolkicie (pakowanie i rozpakowanie {len(inputs)} tekstur)")
    omni.kit.app.get_app().post_quit(1 if problems else 0)


asyncio.ensure_future(main())
