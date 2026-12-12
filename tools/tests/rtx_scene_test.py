"""Scena testowa PBR do porównania backendów Storm i RTX.

Tworzy scenę z podłogą, metalową kulą, chropowatym sześcianem, materiałem
emisyjnym oraz światłami (DomeLight + SphereLight), renderuje viewport i
zapisuje zrzut. Uruchamiane przez `--exec`.
"""

import asyncio
import os

import carb.settings
import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd
from pxr import Gf, Sdf, UsdGeom, UsdLux, UsdShade


def _material(stage, path: str, color, roughness: float, metallic: float, emission=None):
    """Tworzy materiał UsdPreviewSurface."""
    material = UsdShade.Material.Define(stage, path)
    shader = UsdShade.Shader.Define(stage, f"{path}/PreviewSurface")
    shader.CreateIdAttr("UsdPreviewSurface")
    shader.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).Set(Gf.Vec3f(*color))
    shader.CreateInput("roughness", Sdf.ValueTypeNames.Float).Set(roughness)
    shader.CreateInput("metallic", Sdf.ValueTypeNames.Float).Set(metallic)
    if emission:
        shader.CreateInput("emissiveColor", Sdf.ValueTypeNames.Color3f).Set(Gf.Vec3f(*emission))
    material.CreateSurfaceOutput().ConnectToSource(shader.ConnectableAPI(), "surface")
    return material


def _bind(prim, material) -> None:
    """Przypisuje materiał do primu."""
    UsdShade.MaterialBindingAPI(prim).Bind(material)


def _build_scene(stage) -> None:
    """Buduje scenę PBR ze światłami."""
    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.z)
    UsdGeom.SetStageMetersPerUnit(stage, 1.0)

    ground = UsdGeom.Plane.Define(stage, "/World/Ground")
    ground.GetAxisAttr().Set("Z")
    ground.GetWidthAttr().Set(4000.0)
    ground.GetLengthAttr().Set(4000.0)
    _bind(ground.GetPrim(), _material(stage, "/World/Looks/Ground", (0.35, 0.35, 0.38), 0.6, 0.0))

    sphere = UsdGeom.Sphere.Define(stage, "/World/MetalSphere")
    sphere.GetRadiusAttr().Set(80.0)
    UsdGeom.Xformable(sphere).AddTranslateOp().Set(Gf.Vec3d(-160, 0, 80))
    _bind(sphere.GetPrim(), _material(stage, "/World/Looks/Metal", (0.9, 0.75, 0.4), 0.12, 1.0))

    cube = UsdGeom.Cube.Define(stage, "/World/RoughCube")
    cube.GetSizeAttr().Set(140.0)
    UsdGeom.Xformable(cube).AddTranslateOp().Set(Gf.Vec3d(160, 0, 70))
    _bind(cube.GetPrim(), _material(stage, "/World/Looks/Rough", (0.15, 0.5, 0.85), 0.55, 0.0))

    emitter = UsdGeom.Sphere.Define(stage, "/World/Emitter")
    emitter.GetRadiusAttr().Set(25.0)
    UsdGeom.Xformable(emitter).AddTranslateOp().Set(Gf.Vec3d(0, 0, 220))
    _bind(emitter.GetPrim(), _material(stage, "/World/Looks/Emitter", (0.0, 0.0, 0.0), 0.4, 0.0, (8.0, 3.0, 1.0)))

    dome = UsdLux.DomeLight.Define(stage, "/World/DomeLight")
    dome.GetIntensityAttr().Set(600.0)
    dome.GetColorAttr().Set(Gf.Vec3f(0.85, 0.9, 1.0))

    key = UsdLux.SphereLight.Define(stage, "/World/KeyLight")
    key.GetIntensityAttr().Set(120000.0)
    key.GetRadiusAttr().Set(60.0)
    UsdGeom.Xformable(key).AddTranslateOp().Set(Gf.Vec3d(250, -250, 420))


async def main() -> None:
    """Renderuje scenę i zapisuje zrzut."""
    app = omni.kit.app.get_app()
    context = omni.usd.get_context()
    await context.new_stage_async()
    _build_scene(context.get_stage())
    for _ in range(20):
        await app.next_update_async()

    viewport = vp_util.get_active_viewport()
    if viewport is None:
        window = vp_util.create_viewport_window("RTX Scene Test", width=1280, height=720)
        for _ in range(20):
            await app.next_update_async()
        viewport = window.viewport_api if window else None
    if viewport is None:
        print("PROBE viewport missing")
        app.post_quit(1)
        return

    viewport.camera_path = "/OmniverseKit_Persp"
    for _ in range(int(os.environ.get("RTX_TEST_FRAMES", "300"))):
        await app.next_update_async()

    out_dir = os.environ.get("RTX_VP_OUT", "/tmp")
    out_path = os.path.join(out_dir, "scene.png")
    capture = vp_util.capture_viewport_to_file(viewport, out_path)
    await capture.wait_for_result()
    await asyncio.sleep(0.5)

    settings = carb.settings.get_settings()
    print("PROBE renderer:", settings.get("/app/renderer/active"))
    print("PROBE viewport engine:", viewport.hydra_engine, viewport.render_mode)
    print("PROBE captured:", out_path, os.path.getsize(out_path) if os.path.exists(out_path) else 0)
    app.post_quit(0)


asyncio.ensure_future(main())
