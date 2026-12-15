"""Test integracyjny HdRemix w realnym przepływie StageCraft (SetupUI).

Wymaga `RTX_PROJECT_PATH` (projekt USD) oraz `RTX_VP_OUT` (katalog wyników).
Sprawdza aktywację delegata HdRemix w oknie viewportu StageCraft, aktualizacje
sceny, zmianę rozmiaru, wybór obiektu i zapytanie o pozycję świata, zmianę
projektu/sceny, podświetlenie zaznaczenia oraz zamknięcie i ponowne utworzenie
viewportu w jednym procesie.
"""

import asyncio
import hashlib
import os
import time

import carb
import carb.settings
import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd
from pxr import Gf, Sdf, Usd, UsdGeom, UsdLux, UsdShade

OUT = os.environ.get("RTX_VP_OUT", "/tmp")
PROJECT = os.environ["RTX_PROJECT_PATH"]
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


async def capture(viewport, name: str) -> tuple[str, str]:
    path = os.path.join(OUT, name)
    if os.path.exists(path):
        os.remove(path)
    cap = vp_util.capture_viewport_to_file(viewport, path)
    result = await asyncio.wait_for(cap.wait_for_result(), timeout=30)
    for _ in range(50):
        if os.path.exists(path) and os.path.getsize(path) > 0:
            break
        await asyncio.sleep(0.1)
    if not os.path.exists(path):
        raise RuntimeError(f"capture failed: {name}: {result!r}")
    data = open(path, "rb").read()
    digest = hashlib.sha256(data).hexdigest()[:16]
    print(f"PROBE capture {name}: {digest} {len(data)}")
    return path, digest


def build_project(stage) -> None:
    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.z)
    UsdGeom.SetStageMetersPerUnit(stage, 1.0)
    sphere = UsdGeom.Sphere.Define(stage, "/World/SphereB")
    sphere.GetRadiusAttr().Set(1.0)
    UsdGeom.Xformable(sphere).AddTranslateOp().Set(Gf.Vec3d(0, 0, 1))
    material = UsdShade.Material.Define(stage, "/World/Looks/Blue")
    shader = UsdShade.Shader.Define(stage, "/World/Looks/Blue/PreviewSurface")
    shader.CreateIdAttr("UsdPreviewSurface")
    shader.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).Set(Gf.Vec3f(0.1, 0.25, 0.9))
    shader.CreateInput("roughness", Sdf.ValueTypeNames.Float).Set(0.5)
    material.CreateSurfaceOutput().ConnectToSource(shader.ConnectableAPI(), "surface")
    UsdShade.MaterialBindingAPI(sphere.GetPrim()).Bind(material)
    cam = UsdGeom.Camera.Define(stage, "/World/CameraB")
    cam.GetFocalLengthAttr().Set(35)
    cam.GetHorizontalApertureAttr().Set(36)
    UsdGeom.Xformable(cam).AddTranslateOp().Set(Gf.Vec3d(0, -5, 1))
    UsdGeom.Xformable(cam).AddRotateXYZOp().Set(Gf.Vec3f(90, 0, 0))
    sun = UsdLux.DistantLight.Define(stage, "/World/SunB")
    sun.GetIntensityAttr().Set(3.0)
    UsdGeom.Xformable(sun).AddRotateXYZOp().Set(Gf.Vec3f(30, 20, 0))


async def main() -> None:
    started = time.time()
    from lightspeed.trex.contexts.setup import Contexts
    from lightspeed.trex.viewports.shared.widget import extension as vp_ext

    ctx = omni.usd.get_context(Contexts.STAGE_CRAFT.value)
    await frames(20)
    await ctx.open_stage_async(PROJECT)
    await frames(30)
    stage = ctx.get_stage()
    print("PROBE stage", stage.GetRootLayer().identifier if stage else None)

    from lightspeed.common import constants
    from lightspeed.trex.utils.widget.quicklayout import load_layout
    from omni.flux.utils.widget.resources import get_quicklayout_config

    task = load_layout(get_quicklayout_config(constants.LayoutFiles.WORKSPACE_PAGE))
    if task is not None:
        await task

    instance = None
    viewport = None
    for _ in range(180):
        await app.next_update_async()
        instance = vp_ext.get_instance(Contexts.STAGE_CRAFT.value)
        viewport = instance.viewport_api if instance else None
        if viewport is not None and viewport.render_mode == "HdRemixRendererPlugin":
            break
    print(
        "PROBE setup_ui",
        instance is not None,
        "active",
        instance.is_active() if instance else None,
        "engine",
        viewport.hydra_engine if viewport else None,
        "mode",
        viewport.render_mode if viewport else None,
    )
    check(instance is not None, "StageCraft SetupUI exists")
    check(bool(instance and instance.is_active()), "StageCraft viewport is active")
    check(viewport is not None, "StageCraft viewport API is available")
    if viewport is None:
        return
    check(viewport.hydra_engine == "pxr", "viewport uses pxr engine")
    check(
        viewport.render_mode == "HdRemixRendererPlugin",
        "StageCraft viewport uses HdRemixRendererPlugin",
    )
    extmgr = app.get_extension_manager()
    check(extmgr.is_extension_enabled("lightspeed.trex.viewports.manipulators"), "manipulators extension enabled")
    check(
        extmgr.is_extension_enabled("omni.kit.viewport.manipulator.transform"),
        "transform manipulator extension enabled",
    )
    if stage and stage.GetPrimAtPath("/RootNode/Camera"):
        viewport.camera_path = "/RootNode/Camera"
    await frames(15)
    _, h1 = await capture(viewport, "project_a.png")

    if stage and not stage.GetPrimAtPath("/World/ProbeCube"):
        cube = UsdGeom.Cube.Define(stage, "/World/ProbeCube")
        cube.GetSizeAttr().Set(30.0)
        UsdGeom.Xformable(cube).AddTranslateOp().Set(Gf.Vec3d(0, 0, 20))
    await frames(10)
    _, h2 = await capture(viewport, "project_a_edit.png")
    check(h1 != h2, "scene edit in StageCraft updates rendered image")

    viewport.resolution = (800, 450)
    await frames(12)
    resized_path, h3 = await capture(viewport, "resized.png")
    from PIL import Image

    check(viewport.resolution == (800, 450), "StageCraft viewport resolution changes")
    check(Image.open(resized_path).size == (800, 450), "StageCraft capture follows resize")
    viewport.resolution = (960, 540)
    await frames(6)

    project_b = os.path.join(OUT, "project_b.usda")
    stage_b = Usd.Stage.CreateNew(project_b)
    build_project(stage_b)
    stage_b.Save()
    await ctx.open_stage_async(project_b)
    await frames(20)
    viewport.camera_path = "/World/CameraB"
    await frames(25)
    _, h4 = await capture(viewport, "project_b.png")
    check(h3 != h4, "opening another project stage updates rendered image")
    check(viewport.render_mode == "HdRemixRendererPlugin", "render mode survives stage switch")

    from lightspeed.trex.viewports.manipulators.global_selection import GlobalSelection

    gs = GlobalSelection.get_instance()
    res = viewport.resolution
    x, y = int(res[0] // 2), int(res[1] // 2)
    ctx.get_selection().set_selected_prim_paths([], False)
    gs.add_prim_selection(viewport, ((x, y), (x, y), omni.usd.PickingMode.RESET_AND_SELECT))
    picked: list[str] = []
    for _ in range(30):
        await app.next_update_async()
        picked = list(ctx.get_selection().get_selected_prim_paths())
        if picked:
            break
    print("PROBE picked", picked)
    check("/World/SphereB" in picked, "StageCraft picking selects the sphere")

    from lightspeed.hydra.remix.core import RemixRequestQueryType, viewport_api_request_query_hdremix

    query = []
    viewport_api_request_query_hdremix(
        carb.Uint2(x, y),
        lambda path, pos, pixel: query.append(
            (path, tuple(pos) if pos is not None else None, tuple(pixel))
        ),
        request_query_type=RemixRequestQueryType.PATH_AND_WORLDPOS,
    )
    await frames(5)
    print("PROBE query", query)
    check(bool(query) and query[0][0] == "/World/SphereB", "StageCraft query returns picked path")
    check(bool(query) and query[0][1] is not None, "StageCraft query returns world position")

    UsdGeom.Xformable(ctx.get_stage().GetPrimAtPath("/World/SphereB")).GetOrderedXformOps()[0].Set(
        Gf.Vec3d(0.35, 0, 1)
    )
    await frames(8)
    _, h5 = await capture(viewport, "project_b_moved.png")
    ctx.get_selection().set_selected_prim_paths(["/World/SphereB"], False)
    await frames(5)
    _, h6 = await capture(viewport, "project_b_selected.png")
    check(h4 != h5, "transform edit in StageCraft updates rendered image")
    check(h5 != h6, "selection highlight in StageCraft updates rendered image")

    # Zamknięcie i ponowne utworzenie okna viewportu StageCraft (cykl życia delegata).
    instance.show(False)
    await frames(5)
    instance.show(True)
    await frames(20)
    check(viewport.render_mode == "HdRemixRendererPlugin", "re-activated StageCraft viewport keeps HdRemix")
    _, h7 = await capture(viewport, "reactivated.png")
    check(h6 != h7, "re-activated viewport renders")
    print("PROBE elapsed", round(time.time() - started, 1))
    check(not FAILURES, "all HdRemix StageCraft checks passed")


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
