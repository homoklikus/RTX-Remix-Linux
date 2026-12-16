"""GUI check that Kit overlays (grid, selection outline) are occluded by HdRemix geometry.

Runs with a real window (no --headless). A cube stands on the grid plane, seen
from above; with the depth AOV the grid lines behind the cube are hidden.
The script captures the application window to `$RTX_VP_OUT/overlay.png` and
writes the viewport rectangle to `overlay_rect.txt`; the wrapper
`run_depth_overlay_test.sh` compares a run with the depth AOV against a run with
`HDREMIX_DEPTH_AOV=0`.
"""

import asyncio
import os

import carb.settings
import omni.kit.app
import omni.kit.renderer_capture
import omni.kit.viewport.utility as vp_util
import omni.usd
from pxr import Gf, Usd, UsdGeom, UsdLux

OUT = os.environ.get("RTX_VP_OUT", "/tmp")
os.makedirs(OUT, exist_ok=True)
app = omni.kit.app.get_app()


async def frames(count: int) -> None:
    for _ in range(count):
        await app.next_update_async()


def build_scene(path: str) -> None:
    stage = Usd.Stage.CreateNew(path)
    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
    UsdGeom.SetStageMetersPerUnit(stage, 0.01)
    world = UsdGeom.Xform.Define(stage, "/World")
    stage.SetDefaultPrim(world.GetPrim())
    cam = UsdGeom.Camera.Define(stage, "/World/Camera")
    cam.GetClippingRangeAttr().Set(Gf.Vec2f(1.0, 100000.0))
    cam.GetFocalLengthAttr().Set(24.0)
    xf = UsdGeom.Xformable(cam)
    eye = Gf.Vec3d(0.0, 700.0, 1400.0)
    view = Gf.Matrix4d().SetLookAt(eye, Gf.Vec3d(0.0, 0.0, 0.0), Gf.Vec3d(0.0, 1.0, 0.0))
    xf.AddTransformOp().Set(view.GetInverse())
    cube = UsdGeom.Cube.Define(stage, "/World/Cube")
    cube.GetSizeAttr().Set(300.0)
    cube.AddTranslateOp().Set(Gf.Vec3d(0.0, 150.0, 0.0))
    cube.GetDisplayColorAttr().Set([(0.15, 0.15, 0.15)])
    UsdLux.DomeLight.Define(stage, "/World/Dome").GetIntensityAttr().Set(0.3)
    stage.GetRootLayer().Save()


async def main() -> int:
    ctx = omni.usd.get_context()
    await ctx.new_stage_async()
    window = vp_util.create_viewport_window("HdRemix Overlay", width=800, height=600)
    await frames(20)
    window.position_x = 0
    window.position_y = 0
    viewport = window.viewport_api
    path = os.path.join(OUT, "overlay_scene.usda")
    build_scene(path)
    await ctx.open_stage_async(path)
    await frames(5)
    viewport.camera_path = "/World/Camera"
    settings = carb.settings.get_settings()
    settings.set("/app/viewport/grid/enabled", True)
    settings.set(f"/persistent/app/viewport/{viewport.id}/guide/grid/visible", True)
    for _ in range(200):
        if viewport.render_mode == "HdRemixRendererPlugin":
            break
        await app.next_update_async()
    # Select the cube so the selection outline is drawn as well.
    ctx.get_selection().set_selected_prim_paths(["/World/Cube"], True)
    await frames(120)
    print(f"PROBE overlay camera={viewport.camera_path} mpu={UsdGeom.GetStageMetersPerUnit(ctx.get_stage())}")

    capture = omni.kit.renderer_capture.acquire_renderer_capture_interface()
    shot = os.path.join(OUT, "overlay.png")
    if os.path.exists(shot):
        os.remove(shot)
    capture.capture_next_frame_swapchain(shot)
    await frames(3)
    capture.wait_async_capture()
    await frames(3)
    frame = window.frame
    rect = (int(frame.screen_position_x), int(frame.screen_position_y),
            int(frame.computed_width), int(frame.computed_height))
    with open(os.path.join(OUT, "overlay_rect.txt"), "w", encoding="utf-8") as f:
        f.write(" ".join(str(v) for v in rect))
    ok = os.path.exists(shot) and os.path.getsize(shot) > 0
    print(f"PROBE overlay capture {shot} ok={ok} rect={rect}")
    return 0 if ok else 1


async def safe_main() -> None:
    code = 1
    try:
        code = await main()
    except Exception:  # pylint: disable=broad-except
        import traceback

        traceback.print_exc()
    app.post_quit(code)


asyncio.ensure_future(safe_main())
