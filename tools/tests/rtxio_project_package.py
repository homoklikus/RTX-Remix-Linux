"""Pack directories into RTX IO mod.pkg with the Toolkit's own packaging code.

Runs inside the RTX Remix Toolkit (Linux):
    tools/run-toolkit.sh --headless --no-window --exec "<project>/tools/tests/rtxio_project_package.py"
RTXIO_PACKAGE_DIRS: directories separated by ':'; each one is packed in place by
lightspeed.trex.rtxio.core.RtxIoCore.compress_directory (the path the Toolkit
uses when packaging a mod with RTX IO). Prints "RTXIO_PACKAGE <dir> OK <s>" or
"... FAIL <errors>", then quits.
"""

import asyncio
import os
import pathlib
import time

import omni.kit.app
from lightspeed.trex.rtxio.core import RtxIoCore


async def main() -> None:
    dirs = [d for d in os.environ.get("RTXIO_PACKAGE_DIRS", "").split(":") if d]
    core = RtxIoCore()
    failed = False
    for d in dirs:
        start = time.monotonic()
        errors = await core.compress_directory(pathlib.Path(d))
        elapsed = time.monotonic() - start
        pkgs = sorted(p.name for p in pathlib.Path(d).glob("*.pkg"))
        if errors or not pkgs:
            failed = True
            print(f"RTXIO_PACKAGE {d} FAIL {errors or 'no package written'}", flush=True)
        else:
            print(f"RTXIO_PACKAGE {d} OK {elapsed:.2f}s {' '.join(pkgs)}", flush=True)
    print("RTXIO_PACKAGE_DONE " + ("FAIL" if failed else "OK"), flush=True)
    omni.kit.app.get_app().post_quit(1 if failed else 0)


asyncio.ensure_future(main())
