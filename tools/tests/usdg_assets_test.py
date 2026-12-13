"""Weryfikacja zawartości pakietu USDG przez resolver OpenUSD.

Otwiera każdy asset z pakietu przez `ArResolver`, porównuje SHA-256 z plikiem
źródłowym i wypisuje wynik. Uruchamiane przez `--exec` (headless).
"""

import asyncio
import hashlib
import os

import omni.kit.app
from pxr import Ar

CASES = [
    ("textures/albedo.png", "albedo_00001_.png"),
    ("textures/normal.png", "normal_ogl_00001_.png"),
    ("textures/roughness.png", "roughness_00001_.png"),
]


async def main() -> None:
    app = omni.kit.app.get_app()
    for _ in range(20):
        await app.next_update_async()

    package = os.environ["USDG_PACKAGE"]
    source_dir = os.environ["USDG_SOURCE_DIR"]
    resolver = Ar.GetResolver()

    for packaged, source in CASES:
        package_path = f"{package}[{packaged}]"
        resolved = resolver.Resolve(package_path)
        print("PROBE resolve:", package_path, "->", resolved)
        asset = resolver.OpenAsset(Ar.ResolvedPath(resolved)) if resolved else None
        if asset is None:
            print("PROBE FAIL open:", packaged)
            continue
        data = asset.GetBuffer()
        raw = bytes(data[i] for i in range(asset.GetSize()))
        digest = hashlib.sha256(raw).hexdigest()
        with open(os.path.join(source_dir, source), "rb") as fh:
            expected = hashlib.sha256(fh.read()).hexdigest()
        print(
            "PROBE asset:",
            packaged,
            "bytes:", len(raw),
            "sha:", digest[:16],
            "expected:", expected[:16],
            "match:", digest == expected,
        )

    app.post_quit(0)


asyncio.ensure_future(main())
