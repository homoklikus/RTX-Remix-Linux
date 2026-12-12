"""Zapis zrzutu viewportu do PNG po wczytaniu sceny USD.

Uruchamiane przez `--exec` w aplikacji Kit. Ścieżka sceny: pierwszy argument po
`--scena` lub zmienna RTX_VP_STAGE; wynik trafia do RTX_VP_OUT.
"""

import os
import sys

import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd
from pxr import Gf, UsdGeom, UsdLux


def _scene_path() -> str:
    """Zwraca ścieżkę sceny do wczytania (może być pusta dla sceny proceduralnej)."""
    if "--scena" in sys.argv:
        return sys.argv[sys.argv.index("--scena") + 1]
    return os.environ.get("RTX_VP_STAGE", "")


def _build_procedural_stage() -> None:
    """Tworzy scenę z sześcianem, sferą i światłem."""
    context = omni.usd.get_context()
    stage = context.get_stage()

    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.z)
    UsdGeom.SetStageMetersPerUnit(stage, 1.0)

    cube = UsdGeom.Cube.Define(stage, "/World/Cube")
    cube.GetSizeAttr().Set(100.0)
    cube.GetDisplayColorAttr().Set([Gf.Vec3f(0.8, 0.2, 0.2)])
    UsdGeom.Xformable(cube).AddTranslateOp().Set(Gf.Vec3d(0.0, 0.0, 50.0))

    sphere = UsdGeom.Sphere.Define(stage, "/World/Sphere")
    sphere.GetRadiusAttr().Set(60.0)
    sphere.GetDisplayColorAttr().Set([Gf.Vec3f(0.2, 0.5, 0.9)])
    UsdGeom.Xformable(sphere).AddTranslateOp().Set(Gf.Vec3d(300.0, 0.0, 60.0))

    light = UsdLux.DistantLight.Define(stage, "/World/Light")
    light.GetIntensityAttr().Set(3000.0)


async def _load_scene() -> None:
    """Otwiera scenę z dysku albo tworzy scenę proceduralną."""
    context = omni.usd.get_context()
    scene_path = _scene_path()
    if scene_path and os.path.isfile(scene_path):
        await context.open_stage_async(scene_path)
        print("PROBE stage opened:", scene_path)
    else:
        await context.new_stage_async()
        _build_procedural_stage()
        print("PROBE stage procedural")


async def _capture() -> None:
    """Renderuje kilka klatek i zapisuje viewport do pliku."""
    app = omni.kit.app.get_app()
    for _ in range(10):
        await app.next_update_async()

    viewport = vp_util.get_active_viewport()
    window = None
    if viewport is None:
        window = vp_util.create_viewport_window("Render Test", width=960, height=540)
        print("PROBE viewport window:", window)
        for _ in range(10):
            await app.next_update_async()
        viewport = window.viewport_api if window else None
    print("PROBE viewport:", viewport)
    if viewport is None:
        print("PROBE viewport missing")
        return

    if viewport.camera_path is None or not viewport.camera_path:
        viewport.camera_path = "/OmniverseKit_Persp"

    out_dir = os.environ.get("RTX_VP_OUT", "/tmp")
    out_path = os.path.join(out_dir, "viewport.png")
    frames = int(os.environ.get("RTX_VP_FRAMES", "60"))
    for _ in range(frames):
        await app.next_update_async()

    capture = vp_util.capture_viewport_to_file(viewport, out_path)
    await capture.wait_for_result()
    size = os.path.getsize(out_path) if os.path.exists(out_path) else 0
    print("PROBE captured:", out_path, "size", size)
    import carb.settings

    settings = carb.settings.get_settings()
    print("PROBE renderer active:", settings.get("/app/renderer/active"))
    print("PROBE pxr rendermode:", settings.get("/pxr/rendermode"))


async def main() -> None:
    """Punkt wejścia skryptu."""
    await _load_scene()
    await _capture()
    omni.kit.app.get_app().post_quit(0)


import asyncio

asyncio.ensure_future(main())
