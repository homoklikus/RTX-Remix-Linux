"""Test funkcjonalny GUI/viewportu: zaznaczanie, import modelu, tekstura, zapis, eksport.

Uruchamiane przez `--exec` w aplikacji. Wymaga RTX_PROJECT_PATH (projekt
StageCraft) oraz RTX_TEST_DIR (katalog wynikowy wewnątrz projektu).
"""

import asyncio
import os
import pathlib

import carb.settings
import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd
from pxr import Sdf, Usd, UsdGeom, UsdShade


async def _wait_frames(count: int) -> None:
    """Czeka podaną liczbę klatek aplikacji."""
    app = omni.kit.app.get_app()
    for _ in range(count):
        await app.next_update_async()


async def _import_model(source: pathlib.Path, output: pathlib.Path) -> bool:
    """Konwertuje model (FBX) na USD przez ImporterCore."""
    from omni.flux.asset_importer.core.asset_importer import ImporterCore

    importer = ImporterCore()
    config = {"data": [{"input_path": str(source), "output_path": str(output)}]}
    return await importer.import_batch_async(config)


def _reference_model(stage, prim_path: str, model_path: pathlib.Path) -> None:
    """Wstawia model do sceny jako referencję."""
    prim = stage.DefinePrim(prim_path, "Xform")
    prim.GetReferences().AddReference(str(model_path))


def _create_textured_material(stage, texture: pathlib.Path) -> None:
    """Tworzy materiał z teksturą podłączoną do Base Color."""
    material = UsdShade.Material.Define(stage, "/World/Looks/ImportedTexture")
    shader = UsdShade.Shader.Define(stage, "/World/Looks/ImportedTexture/PreviewSurface")
    shader.CreateIdAttr("UsdPreviewSurface")
    material.CreateSurfaceOutput().ConnectToSource(shader.ConnectableAPI(), "surface")

    reader = UsdShade.Shader.Define(stage, "/World/Looks/ImportedTexture/TextureReader")
    reader.CreateIdAttr("UsdUVTexture")
    reader.CreateInput("file", Sdf.ValueTypeNames.Asset).Set(str(texture))
    reader.CreateInput("sourceColorSpace", Sdf.ValueTypeNames.Token).Set("sRGB")
    shader.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).ConnectToSource(
        reader.ConnectableAPI(), "rgb"
    )


async def _select_prims(stage, prim_paths: list[str]) -> list[str]:
    """Ustawia zaznaczenie w kontekście USD i zwraca potwierdzenie."""
    context = omni.usd.get_context()
    selection = context.get_selection()
    selection.set_selected_prim_paths(prim_paths, True)
    await _wait_frames(5)
    return list(selection.get_selected_prim_paths())


async def main() -> None:
    """Punkt wejścia testu."""
    project_path = os.environ["RTX_PROJECT_PATH"]
    test_dir = pathlib.Path(os.environ["RTX_TEST_DIR"])
    test_dir.mkdir(parents=True, exist_ok=True)

    from lightspeed.trex.contexts.setup import Contexts

    await _wait_frames(30)
    usd_context = omni.usd.get_context(Contexts.STAGE_CRAFT.value)
    await usd_context.open_stage_async(project_path)
    await _wait_frames(30)
    stage = usd_context.get_stage()
    print("PROBE stage:", stage.GetRootLayer().identifier)

    children = list(stage.GetPrimAtPath("/").GetChildren())
    print("PROBE top-level prims:", [p.GetPath().pathString for p in children])

    selection_paths = [p.GetPath().pathString for p in children[1:3]] or ["/"]
    selected = await _select_prims(stage, selection_paths)
    print("PROBE selected:", selected)

    manipulator_ext = "omni.kit.viewport.manipulator.transform"
    ext_manager = omni.kit.app.get_app().get_extension_manager()
    print(
        "PROBE manipulator ext:",
        ext_manager.is_extension_enabled(manipulator_ext),
        ext_manager.get_enabled_extension_id(manipulator_ext),
    )

    fbx = pathlib.Path(os.environ["RTX_IMPORT_FBX"])
    imported_usd = test_dir / "imported_model.usd"
    imported = await _import_model(fbx, imported_usd)
    print("PROBE imported:", imported, imported_usd.exists(), imported_usd.stat().st_size if imported_usd.exists() else 0)
    if imported_usd.exists():
        _reference_model(stage, "/World/ImportedModel", imported_usd)

    texture = pathlib.Path(os.environ["RTX_IMPORT_TEXTURE"])
    _create_textured_material(stage, texture)
    shader = stage.GetPrimAtPath("/World/Looks/ImportedTexture/TextureReader")
    print("PROBE texture asset:", shader.GetAttribute("inputs:file").Get())

    await _wait_frames(20)

    saved = test_dir / "saved_project.usda"
    stage.GetRootLayer().Export(str(saved))
    print("PROBE saved:", saved.exists(), saved.stat().st_size if saved.exists() else 0)

    exported = test_dir / "exported_flat.usda"
    stage.Export(str(exported))
    print("PROBE exported:", exported.exists(), exported.stat().st_size if exported.exists() else 0)

    reopened = Usd.Stage.Open(str(exported))
    print("PROBE exported prims:", [p.GetName() for p in reopened.GetPrimAtPath("/World").GetChildren()])

    viewport = vp_util.get_active_viewport()
    if viewport is None:
        window = vp_util.create_viewport_window(
            "Functional Test", usd_context_name=Contexts.STAGE_CRAFT.value, width=960, height=540
        )
        await _wait_frames(20)
        viewport = window.viewport_api if window else None
    print("PROBE viewport:", viewport, "engine:", viewport.hydra_engine if viewport else None)

    settings = carb.settings.get_settings()
    print("PROBE rendermode:", settings.get("/pxr/rendermode"))

    if viewport is not None:
        await _wait_frames(60)
        out_path = test_dir / "functional_viewport.png"
        capture = vp_util.capture_viewport_to_file(viewport, str(out_path))
        await capture.wait_for_result()
        await _wait_frames(10)
        print("PROBE captured:", out_path.exists(), out_path.stat().st_size if out_path.exists() else 0)

    print("PROBE done")
    omni.kit.app.get_app().post_quit(0)


asyncio.ensure_future(main())
