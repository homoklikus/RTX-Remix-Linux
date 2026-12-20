"""Stage 8 full remaster cycle, Toolkit part (runs inside the Toolkit with --exec).

Environment:
  CYCLE_OUT       output directory (project, renders, package, report lines)
  CYCLE_REMIX_DIR the game's rtx-remix directory (Linux path)
  CYCLE_CAPTURE   capture USD made by the runtime (Wine or native)
  CYCLE_PBR_DIR   directory with albedo*.png, normal*.png, roughness*.png (ComfyUI PBRify output)

Steps (each prints "CYCLE <step> PASS|FAIL <detail>"):
  project   ProjectWizardCore.setup_project: project + mod layer linked into rtx-remix/mods
  render0   HdRemix render of the project before the edits
  ingest    PNG -> DDS with omni.flux.nvtt.core (albedo BC7 sRGB, normal BC5, roughness BC4)
  edit      on the mod layer: PBR material replacing the first captured material, a transform
            change of the first captured mesh, a sphere light under it; layer saved
  reopen    new stage, project opened again, the three edits read back
  render1   HdRemix render after the reopen; must differ from render0
  package   PackagingCore.package_async with RTX IO packing; mod.usda and .pkg in the output
"""

import asyncio
import os
import pathlib
import traceback

import carb
import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd
from pxr import Gf, Sdf, Usd, UsdGeom, UsdLux, UsdShade

APP = omni.kit.app.get_app()
OUT = pathlib.Path(os.environ["CYCLE_OUT"])
REMIX_DIR = pathlib.Path(os.environ["CYCLE_REMIX_DIR"])
CAPTURE = pathlib.Path(os.environ["CYCLE_CAPTURE"])
PBR_DIR = pathlib.Path(os.environ["CYCLE_PBR_DIR"])
PROJECT = OUT / "project" / "Stage8Remaster.usda"
RESULTS: dict = {}


def report(step: str, ok: bool, detail: str = "") -> None:
    RESULTS[step] = ok
    print(f"CYCLE {step} {'PASS' if ok else 'FAIL'} {detail}", flush=True)


async def frames(n: int) -> None:
    for _ in range(n):
        await APP.next_update_async()


async def wait_shaders(limit: int = 3000) -> None:
    """Waits until HdRemix has no shader compilation in flight (see hdremix tests), then 40 frames."""
    import ctypes
    fn = None
    with open("/proc/self/maps", encoding="utf-8", errors="replace") as maps:
        for line in maps:
            parts = line.split(None, 5)
            if len(parts) == 6 and parts[5].strip().endswith("/HdRemix.so"):
                fn = getattr(ctypes.CDLL(parts[5].strip()), "hdremix_shadercompilationcount", None)
                break
    if fn is None:
        await frames(120)
        return
    fn.restype = ctypes.c_int
    zero = 0
    for _ in range(limit):
        zero = zero + 1 if fn() == 0 else 0
        if zero >= 40:
            return
        await APP.next_update_async()


async def render(viewport, name: str) -> pathlib.Path:
    await wait_shaders()
    path = OUT / name
    cap = vp_util.capture_viewport_to_file(viewport, str(path))
    await asyncio.wait_for(cap.wait_for_result(), timeout=60)
    for _ in range(100):
        if path.exists() and path.stat().st_size > 0:
            break
        await frames(1)
    return path


def image_stats(path: pathlib.Path):
    from PIL import Image
    import numpy as np
    a = np.asarray(Image.open(path).convert("RGB"), dtype=np.float64)
    return a


def first(paths, pattern):
    items = sorted(paths.glob(pattern))
    return items[0] if items else None


async def main() -> None:
    from lightspeed.trex.contexts.setup import Contexts
    from lightspeed.trex.project_wizard.core import ProjectWizardCore

    await frames(30)
    PROJECT.parent.mkdir(parents=True, exist_ok=True)

    # project
    schema = {
        "existing_project": False,
        "project_file": PROJECT,
        "remix_directory": REMIX_DIR,
        "existing_mods": [],
        "mod_file": None,
        "capture_file": CAPTURE,
        "extract_rtxio_packages": False,
        "extract_rtxio_overwrite_existing": False,
    }
    await ProjectWizardCore().setup_project(schema, dry_run=False)
    mod_file = PROJECT.parent / "mod.usda"
    report("project", PROJECT.exists() and mod_file.exists(), str(PROJECT))
    if not RESULTS["project"]:
        return

    ctx = omni.usd.get_context(Contexts.STAGE_CRAFT.value)
    await ctx.open_stage_async(str(PROJECT))
    await frames(60)
    window = vp_util.create_viewport_window("Cycle", usd_context_name=Contexts.STAGE_CRAFT.value, width=1280, height=720)
    viewport = window.viewport_api
    viewport.resolution = (1280, 720)
    if viewport.render_mode != "HdRemixRendererPlugin":
        viewport.set_hd_engine("pxr", "HdRemixRendererPlugin")
    await frames(120)
    r0 = await render(viewport, "render0.png")
    report("render0", r0.exists() and r0.stat().st_size > 0, str(r0))

    # ingest
    from omni.flux.nvtt.core import BlockFormat, MipmapFilter, encode_dds, is_dds
    assets = PROJECT.parent / "assets" / "pbr"
    assets.mkdir(parents=True, exist_ok=True)
    plan = [("albedo*.png", "albedo.a.rtex.dds", BlockFormat.BC7, True),
            ("normal*.png", "normal.n.rtex.dds", BlockFormat.BC5, False),
            ("roughness*.png", "roughness.r.rtex.dds", BlockFormat.BC4, False)]
    ingested = {}
    ok = True
    for pattern, out_name, block, gamma in plan:
        src = first(PBR_DIR, pattern)
        if src is None:
            ok = False
            continue
        dst = assets / out_name
        encode_dds(src, dst, block_format=block, gamma_encoded=gamma, mip_filter=MipmapFilter.BOX)
        ok = ok and is_dds(dst)
        ingested[pattern.split("*")[0]] = dst
    report("ingest", ok and len(ingested) == 3, " ".join(p.name for p in ingested.values()))

    # edit (mod layer)
    stage = ctx.get_stage()
    capture_materials = [p for p in stage.Traverse() if p.GetTypeName() == "Material" and "/Looks/" in str(p.GetPath())]
    capture_meshes = [p for p in stage.Traverse() if p.GetTypeName() == "Mesh" and "/meshes/" in str(p.GetPath())]
    mod_layer = Sdf.Layer.FindOrOpen(str(mod_file))
    mat_path = capture_materials[0].GetPath() if capture_materials else None
    mesh_path = capture_meshes[0].GetPath() if capture_meshes else None
    # Captured meshes are /RootNode/meshes/mesh_<hash> (Mesh) or mesh_<hash>/mesh: edit the mesh_<hash> prim.
    if mesh_path is not None and mesh_path.GetParentPath().name != "meshes":
        mesh_path = mesh_path.GetParentPath()
    edit_ok = bool(mat_path and mesh_path and mod_layer)
    if edit_ok:
        with Usd.EditContext(stage, mod_layer):
            shader = UsdShade.Shader.Define(stage, mat_path.AppendChild("Shader"))
            shader.CreateIdAttr("mdl")
            shader.GetPrim().CreateAttribute("info:implementationSource", Sdf.ValueTypeNames.Token).Set("sourceAsset")
            shader.GetPrim().CreateAttribute("info:mdl:sourceAsset", Sdf.ValueTypeNames.Asset).Set(Sdf.AssetPath("AperturePBR_Opacity.mdl"))
            shader.GetPrim().CreateAttribute("info:mdl:sourceAsset:subIdentifier", Sdf.ValueTypeNames.Token).Set("AperturePBR_Opacity")
            rel = lambda p: "./" + os.path.relpath(p, mod_file.parent)
            shader.CreateInput("diffuse_texture", Sdf.ValueTypeNames.Asset).Set(Sdf.AssetPath(rel(ingested["albedo"])))
            shader.CreateInput("normalmap_texture", Sdf.ValueTypeNames.Asset).Set(Sdf.AssetPath(rel(ingested["normal"])))
            shader.CreateInput("reflectionroughness_texture", Sdf.ValueTypeNames.Asset).Set(Sdf.AssetPath(rel(ingested["roughness"])))
            UsdShade.Material(stage.GetPrimAtPath(mat_path)).CreateSurfaceOutput("mdl").ConnectToSource(shader.ConnectableAPI(), "out")
            xf = UsdGeom.Xformable(stage.GetPrimAtPath(mesh_path))
            translate = xf.AddTranslateOp(UsdGeom.XformOp.PrecisionDouble, "cycle")
            translate.Set(Gf.Vec3d(0.0, 5.0, 0.0))
            light = UsdLux.SphereLight.Define(stage, mesh_path.AppendChild("CycleLight"))
            light.CreateIntensityAttr(5000.0)
            light.CreateRadiusAttr(2.0)
            light.CreateColorAttr(Gf.Vec3f(1.0, 0.6, 0.3))
        mod_layer.Save()
    report("edit", edit_ok, f"material {mat_path} mesh {mesh_path}")

    # reopen
    await ctx.new_stage_async()
    await frames(30)
    await ctx.open_stage_async(str(PROJECT))
    await frames(60)
    stage = ctx.get_stage()
    reopened = False
    if edit_ok:
        sh = UsdShade.Shader(stage.GetPrimAtPath(mat_path.AppendChild("Shader")))
        tex = sh.GetInput("diffuse_texture").Get() if sh else None
        xf = UsdGeom.Xformable(stage.GetPrimAtPath(mesh_path))
        ops = [op.GetOpName() for op in xf.GetOrderedXformOps()]
        light = stage.GetPrimAtPath(mesh_path.AppendChild("CycleLight"))
        reopened = bool(tex and "albedo" in str(tex.path)) and "xformOp:translate:cycle" in ops and light.IsValid()
    report("reopen", reopened, "material texture, transform op and light read back")

    viewport = vp_util.get_active_viewport() or viewport
    if viewport.render_mode != "HdRemixRendererPlugin":
        viewport.set_hd_engine("pxr", "HdRemixRendererPlugin")
    await frames(120)
    r1 = await render(viewport, "render1.png")
    diff = -1.0
    try:
        import numpy as np
        a, b = image_stats(r0), image_stats(r1)
        diff = float(np.abs(a - b).mean()) if a.shape == b.shape else -1.0
    except Exception:  # noqa: BLE001
        traceback.print_exc()
    report("render1", r1.exists() and diff > 0.5, f"mean abs difference to render0 {diff:.2f}")

    # package (mod + RTX IO)
    from lightspeed.trex.packaging.core import PackagingCore
    out_pkg = OUT / "package"
    out_pkg.mkdir(parents=True, exist_ok=True)
    pkg_schema = {
        "context_name": Contexts.STAGE_CRAFT.value,
        "mod_layer_paths": [mod_file],
        "selected_layer_paths": [mod_file],
        "output_directory": out_pkg,
        "packaging_mode": "import",
        "mod_name": "Stage8Remaster",
        "mod_version": "1.0.0",
        "mod_details": "Stage 8 remaster cycle test",
        "rtxio_pack": True,
    }
    try:
        result = await PackagingCore().package_async_with_exceptions(pkg_schema)
        print("CYCLE package result", result, flush=True)
    except Exception:  # noqa: BLE001
        traceback.print_exc()
    pkgs = sorted(p.name for p in out_pkg.rglob("*.pkg"))
    root = first(out_pkg, "mod.usd*")
    report("package", bool(root) and bool(pkgs), f"root {root.name if root else None}, pkg {pkgs[:3]}")


async def safe_main() -> None:
    try:
        await main()
    except Exception:  # noqa: BLE001
        traceback.print_exc()
        report("exception", False, "unhandled exception")
    ok = bool(RESULTS) and all(RESULTS.values())
    print(f"CYCLE RESULT {'PASS' if ok else 'FAIL'}", flush=True)
    APP.post_uncancellable_quit(0 if ok else 1)


asyncio.ensure_future(safe_main())
