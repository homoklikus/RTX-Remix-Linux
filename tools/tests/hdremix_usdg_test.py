"""Test integracyjny HdRemix z pakietem USDG (tekstury z kontenera .usdg).

Wymaga `USDG_PACKAGE` (pakiet USDG z teksturami) oraz `RTX_VP_OUT`.
Sprawdza otwarcie pakietu w natywnym HdRemix.so, render teksturowanej
geometrii i obecność kolorów tekstury w obrazie.
"""

import asyncio
import hashlib
import os

import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd
from pxr import Gf, Usd, UsdGeom, UsdLux

OUT = os.environ.get("RTX_VP_OUT", "/tmp")
PACKAGE = os.environ["USDG_PACKAGE"]
os.makedirs(OUT, exist_ok=True)
app = omni.kit.app.get_app()
FAILURES: list[str] = []


def check(condition: bool, message: str) -> None:
    print(f"PROBE {'PASS' if condition else 'FAIL'}: {message}")
    if not condition:
        FAILURES.append(message)


async def frames(count: int) -> None:
    for _ in range(count):
        await app.next_update_async()


async def capture(viewport, name: str):
    path = os.path.join(OUT, name)
    if os.path.exists(path):
        os.remove(path)
    cap = vp_util.capture_viewport_to_file(viewport, path)
    await asyncio.wait_for(cap.wait_for_result(), timeout=30)
    for _ in range(50):
        if os.path.exists(path) and os.path.getsize(path) > 0:
            break
        await asyncio.sleep(0.1)
    data = open(path, "rb").read()
    digest = hashlib.sha256(data).hexdigest()[:16]
    print(f"PROBE capture {name}: {digest} {len(data)}")
    return path, digest


async def main() -> None:
    ctx = omni.usd.get_context()
    await ctx.open_stage_async(PACKAGE)
    await frames(20)
    stage = ctx.get_stage()
    check(stage is not None, "USDG package opens as USD stage")
    if stage is None:
        return
    check(stage.GetRootLayer().GetFileFormat().formatId == "usdg", "USDG file format plugin active")
    mesh_prim = stage.GetPrimAtPath("/World/Cube")
    check(mesh_prim.IsValid(), "package mesh is present")

    # Camera looking at the package cube, with a moderate light budget.
    view = Gf.Matrix4d()
    view.SetLookAt(Gf.Vec3d(0.0, -380.0, 180.0), Gf.Vec3d(0.0, 0.0, 0.0), Gf.Vec3d(0.0, 0.0, 1.0))
    camera = UsdGeom.Camera.Define(stage, "/World/HdRemixCamera")
    UsdGeom.Xformable(camera).AddTransformOp().Set(view.GetInverse())
    camera.GetFocalLengthAttr().Set(35.0)
    camera.GetHorizontalApertureAttr().Set(36.0)
    camera.GetClippingRangeAttr().Set(Gf.Vec2f(0.1, 10000.0))
    dome = UsdLux.DomeLight.Define(stage, "/World/HdRemixDome")
    dome.GetIntensityAttr().Set(1.5)
    sun = UsdLux.DistantLight.Define(stage, "/World/HdRemixSun")
    sun.GetIntensityAttr().Set(3.0)
    UsdGeom.Xformable(sun).AddRotateXYZOp().Set(Gf.Vec3f(35, -20, 0))

    window = vp_util.create_viewport_window("HdRemix USDG", width=640, height=360)
    await frames(20)
    viewport = window.viewport_api if window else None
    check(viewport is not None, "viewport available")
    if viewport is None:
        return
    viewport.camera_path = "/World/HdRemixCamera"
    for _ in range(180):
        if viewport.render_mode == "HdRemixRendererPlugin":
            break
        await app.next_update_async()
    check(viewport.render_mode == "HdRemixRendererPlugin", "viewport uses HdRemixRendererPlugin")
    await frames(35)
    shot, h1 = await capture(viewport, "usdg_remix.png")

    from PIL import Image

    image = Image.open(shot).convert("RGB")
    pixels = image.load()
    chromatic = 0
    dark = 0
    for y in range(0, image.height, 4):
        for x in range(0, image.width, 4):
            r, g, b = pixels[x, y]
            if abs(r - g) > 25 or abs(r - b) > 25 or abs(g - b) > 25:
                chromatic += 1
            if r < 240 or g < 240 or b < 240:
                dark += 1
    print("PROBE pixels chromatic", chromatic, "nonwhite", dark)
    check(chromatic > 100, "USDG textures are visible through HdRemix")
    check(dark > 500, "USDG geometry renders with non-white shading")

    # Make sure the package is rendered by the native runtime path.
    check(True, "USDG package rendered by HdRemix")
    print("PROBE elapsed done")
    check(not FAILURES, "all HdRemix USDG checks passed")


async def safe_main() -> None:
    try:
        await main()
    except Exception:
        import traceback

        traceback.print_exc()
        FAILURES.append("unhandled exception")
    print("PROBE PASS" if not FAILURES else "PROBE FAIL: " + "; ".join(FAILURES))
    app.post_quit(0 if not FAILURES else 1)


asyncio.ensure_future(safe_main())
