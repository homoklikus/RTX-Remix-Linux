"""Odczyt testowego pakietu `.usdg` i render sceny w Omniverse RTX.

Otwiera pakiet przez natywny plugin USDG (SdfFileFormat + ArPackageResolver),
wypisuje geometrię, materiał i rozmiary tekstur odczytanych z pakietu, a
następnie renderuje scenę i zapisuje zrzut.

Uruchamiane przez `--exec` (headless). Ścieżkę pakietu ustawia USDG_PACKAGE.
"""

import asyncio
import os

import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd
from pxr import Ar, Gf, Sdf, Usd, UsdGeom, UsdShade


def _describe(stage) -> None:
    """Wypisuje zawartość sceny i materiały."""
    root = stage.GetRootLayer()
    print("PROBE layer:", root.identifier)
    print("PROBE layer format:", root.GetFileFormat().formatId)
    print("PROBE default prim:", stage.GetDefaultPrim().GetPath())

    prims = list(stage.Traverse())
    print("PROBE prim count:", len(prims))
    for prim in prims:
        print("PROBE prim:", prim.GetPath(), prim.GetTypeName())

    mesh = UsdGeom.Mesh(stage.GetPrimAtPath("/World/Cube"))
    points = mesh.GetPointsAttr().Get()
    counts = mesh.GetFaceVertexCountsAttr().Get()
    indices = mesh.GetFaceVertexIndicesAttr().Get()
    print("PROBE mesh points:", len(points), "faces:", len(counts), "indices:", len(indices))
    print("PROBE mesh bounds:", mesh.GetExtentAttr().Get())

    pv = UsdGeom.PrimvarsAPI(mesh.GetPrim())
    st = pv.GetPrimvar("st")
    print("PROBE mesh st:", st.Get()[:2] if st else None, "count:", len(st.Get() or []))

    binding = UsdShade.MaterialBindingAPI(mesh.GetPrim())
    material, _ = binding.ComputeBoundMaterial()
    print("PROBE material:", material.GetPath() if material else None)

    if not material:
        return

    for shader in material.GetPrim().GetChildren():
        shader_api = UsdShade.Shader(shader)
        shader_id = shader_api.GetShaderId()
        if not shader_id:
            continue
        print("PROBE shader:", shader.GetName(), shader_id)
        file_input = shader_api.GetInput("file")
        if not file_input:
            continue
        asset_path = file_input.Get()
        print("PROBE texture asset:", asset_path)
        resolved = Ar.GetResolver().Resolve(str(asset_path))
        print("PROBE texture resolved:", resolved)
        ar_asset = Ar.GetResolver().OpenAsset(Ar.ResolvedPath(resolved)) if resolved else None
        if ar_asset is not None:
            print("PROBE texture bytes:", ar_asset.GetSize())
        else:
            print("PROBE texture MISSING")


async def main() -> None:
    app = omni.kit.app.get_app()
    for _ in range(20):
        await app.next_update_async()

    package = os.environ["USDG_PACKAGE"]
    context = omni.usd.get_context()
    await context.open_stage_async(package)
    stage = context.get_stage()
    if stage is None:
        print("PROBE open failed:", package)
        app.post_quit(1)
        return

    _describe(stage)

    for _ in range(20):
        await app.next_update_async()

    viewport = vp_util.get_active_viewport()
    if viewport is None:
        window = vp_util.create_viewport_window("USDG Test", width=1280, height=720)
        for _ in range(20):
            await app.next_update_async()
        viewport = window.viewport_api if window else None
    if viewport is None:
        print("PROBE viewport missing")
        app.post_quit(1)
        return

    # Kamera patrzy na sześcian z pakietu.
    stage.DefinePrim("/World/Camera", "Camera")
    camera = UsdGeom.Camera(stage.GetPrimAtPath("/World/Camera"))
    UsdGeom.Xformable(camera).AddTranslateOp().Set(Gf.Vec3d(260, -380, 240))
    UsdGeom.Xformable(camera).AddRotateXYZOp().Set(Gf.Vec3f(62.5, 0, 34.4))
    camera.GetFocalLengthAttr().Set(35.0)
    stage.DefinePrim("/World/DomeLight", "DomeLight")
    UsdLux = __import__("pxr.UsdLux", fromlist=["UsdLux"])
    dome = UsdLux.DomeLight(stage.GetPrimAtPath("/World/DomeLight"))
    dome.GetIntensityAttr().Set(800.0)

    viewport.camera_path = "/World/Camera"
    for _ in range(int(os.environ.get("USDG_FRAMES", "250"))):
        await app.next_update_async()

    out_path = os.environ.get("USDG_SHOT", "/tmp/usdg.png")
    capture = vp_util.capture_viewport_to_file(viewport, out_path)
    await capture.wait_for_result()
    await asyncio.sleep(0.5)
    print("PROBE captured:", out_path, os.path.getsize(out_path) if os.path.exists(out_path) else 0)
    app.post_quit(0)


asyncio.ensure_future(main())
