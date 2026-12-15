"""Diagnostyczny test tworzenia i niszczenia okien viewportu w jednym procesie.

Służy do analizy stabilności viewportu w trybie headless (Remix/Storm/RTX,
z `--no-window` i bez). Wymaga `RTX_VP_OUT`; liczba cykli z `PROBE_CYCLES`.
"""

import asyncio
import os

import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd
from pxr import Gf, Sdf, Usd, UsdGeom, UsdLux, UsdShade

OUT = os.environ.get("RTX_VP_OUT", "/tmp")
os.makedirs(OUT, exist_ok=True)
CYCLES = int(os.environ.get("PROBE_CYCLES", "6"))
CAPTURE = os.environ.get("PROBE_CAPTURE", "0") == "1"
app = omni.kit.app.get_app()


async def frames(n: int) -> None:
    for _ in range(n):
        await app.next_update_async()


def build_stage(stage) -> None:
    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
    sphere = UsdGeom.Sphere.Define(stage, "/World/Sphere")
    sphere.GetRadiusAttr().Set(1.0)
    mat = UsdShade.Material.Define(stage, "/World/Looks/Mat")
    sh = UsdShade.Shader.Define(stage, "/World/Looks/Mat/PreviewSurface")
    sh.CreateIdAttr("UsdPreviewSurface")
    sh.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).Set(Gf.Vec3f(0.8, 0.2, 0.1))
    mat.CreateSurfaceOutput().ConnectToSource(sh.ConnectableAPI(), "surface")
    UsdShade.MaterialBindingAPI(sphere.GetPrim()).Bind(mat)
    cam = UsdGeom.Camera.Define(stage, "/World/Camera")
    cam.GetFocalLengthAttr().Set(35)
    cam.GetHorizontalApertureAttr().Set(36)
    v = Gf.Matrix4d()
    v.SetLookAt(Gf.Vec3d(0, 0, 6), Gf.Vec3d(0, 0, 0), Gf.Vec3d(0, 1, 0))
    UsdGeom.Xformable(cam).AddTransformOp().Set(v.GetInverse())
    dome = UsdLux.DomeLight.Define(stage, "/World/Dome")
    dome.GetIntensityAttr().Set(3.0)


async def main() -> None:
    ctx = omni.usd.get_context()
    await ctx.new_stage_async()
    build_stage(ctx.get_stage())
    await frames(10)
    for i in range(CYCLES):
        window = vp_util.create_viewport_window(
            f"Probe Viewport {i}", width=320, height=180)
        print(f"PROBE create {i} ok={window is not None}", flush=True)
        if window is None:
            continue
        await frames(4)
        vp = window.viewport_api
        if vp is not None:
            vp.camera_path = "/World/Camera"
        await frames(12)
        if CAPTURE and vp is not None:
            path = os.path.join(OUT, f"viewport_{i}.png")
            cap = vp_util.capture_viewport_to_file(vp, path)
            await asyncio.wait_for(cap.wait_for_result(), timeout=30)
            print(f"PROBE capture {i} size={os.path.getsize(path) if os.path.exists(path) else 0}", flush=True)
        window.destroy()
        await frames(4)
        del window
        print(f"PROBE destroy {i} ok", flush=True)
    print("PROBE PASS", flush=True)


async def safe_main() -> None:
    try:
        await main()
    except Exception:
        import traceback
        traceback.print_exc()
    app.post_quit(0)


asyncio.ensure_future(safe_main())
