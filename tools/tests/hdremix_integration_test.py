"""Test integracyjny natywnego delegata HdRemix.so w Toolkit (backend `remix`).

Uruchamiane przez `--exec` w aplikacji Kit z backendem `remix`. Sprawdza:
render przez natywny runtime, aktualizacje materiałów i transformacji, wybór
obiektów i pozycję świata, podświetlenie zaznaczenia, materiał z teksturą PNG,
zmianę rozmiaru viewportu oraz przełączenie sceny. Cykl życia delegata/runtime
jest weryfikowany przez `tools/native/tests/hdremix_plugin_test.cpp` (powtarzane
cykle delegata) oraz test StageCraft (ukrycie/ponowne pokazanie viewportu).
Wyniki zapisuje w katalogu `RTX_VP_OUT`.
"""

import asyncio
import hashlib
import os
import time

import carb
import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd
from pxr import Gf, Sdf, Usd, UsdGeom, UsdLux, UsdShade

OUT = os.environ.get("RTX_VP_OUT", "/tmp")
os.makedirs(OUT, exist_ok=True)
app = omni.kit.app.get_app()
FAILURES: list[str] = []


def check(condition: bool, message: str) -> None:
    """Zapisuje wynik sprawdzenia i wypisuje go w logu."""
    print(f"PROBE {'PASS' if condition else 'FAIL'}: {message}")
    if not condition:
        FAILURES.append(message)


def _dump_stacks(tag: str) -> None:
    import importlib.util
    try:
        spec = importlib.util.spec_from_file_location(
            "hang_diag", os.path.join(os.path.dirname(os.path.abspath(__file__)), "hang_diag.py"))
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        mod.dump_stacks(os.environ.get("RTX_VP_OUT", "/tmp"), tag)
    except Exception as exc:  # pylint: disable=broad-except
        print(f"PROBE hang stacks failed: {exc}", flush=True)


async def frames(count: int) -> None:
    for _ in range(count):
        await app.next_update_async()


def make_material(stage, path: str, color, rough=0.5, metal=0.0, texture=None):
    mat = UsdShade.Material.Define(stage, path)
    sh = UsdShade.Shader.Define(stage, path + "/PreviewSurface")
    sh.CreateIdAttr("UsdPreviewSurface")
    sh.CreateInput("roughness", Sdf.ValueTypeNames.Float).Set(rough)
    sh.CreateInput("metallic", Sdf.ValueTypeNames.Float).Set(metal)
    if texture:
        tex = UsdShade.Shader.Define(stage, path + "/Tex")
        tex.CreateIdAttr("UsdUVTexture")
        tex.CreateInput("file", Sdf.ValueTypeNames.Asset).Set(texture)
        tex.CreateInput("sourceColorSpace", Sdf.ValueTypeNames.Token).Set("sRGB")
        sh.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).ConnectToSource(
            tex.ConnectableAPI(), "rgb"
        )
    else:
        sh.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).Set(Gf.Vec3f(*color))
    mat.CreateSurfaceOutput().ConnectToSource(sh.ConnectableAPI(), "surface")
    return mat


def build_main_scene(stage, variant: int = 0) -> None:
    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.z)
    UsdGeom.SetStageMetersPerUnit(stage, 1.0)
    ground = UsdGeom.Plane.Define(stage, "/World/Ground")
    ground.GetAxisAttr().Set("Z")
    ground.GetWidthAttr().Set(4000.0)
    ground.GetLengthAttr().Set(4000.0)
    UsdShade.MaterialBindingAPI(ground.GetPrim()).Bind(
        make_material(stage, "/World/Looks/Ground", (0.35, 0.35, 0.38), 0.6)
    )
    cube = UsdGeom.Cube.Define(stage, "/World/Cube")
    cube.GetSizeAttr().Set(140.0)
    UsdGeom.Xformable(cube).AddTranslateOp().Set(
        Gf.Vec3d(160 if variant == 0 else -80, -80 if variant == 0 else 60, 70)
    )
    UsdShade.MaterialBindingAPI(cube.GetPrim()).Bind(
        make_material(
            stage,
            "/World/Looks/Cube",
            (0.1, 0.5, 0.9) if variant == 0 else (0.9, 0.2, 0.1),
            0.5,
        )
    )
    emitter = UsdGeom.Sphere.Define(stage, "/World/Emitter")
    emitter.GetRadiusAttr().Set(25.0)
    UsdGeom.Xformable(emitter).AddTranslateOp().Set(Gf.Vec3d(0, 100, 220))
    UsdShade.MaterialBindingAPI(emitter.GetPrim()).Bind(
        make_material(stage, "/World/Looks/Emitter", (0.0, 0.0, 0.0), 0.4)
    )
    dome = UsdLux.DomeLight.Define(stage, "/World/DomeLight")
    dome.GetIntensityAttr().Set(8.0)
    dome.GetColorAttr().Set(Gf.Vec3f(0.85, 0.9, 1.0))
    key = UsdLux.SphereLight.Define(stage, "/World/KeyLight")
    key.GetIntensityAttr().Set(20000.0)
    key.GetRadiusAttr().Set(60.0)
    UsdGeom.Xformable(key).AddTranslateOp().Set(Gf.Vec3d(250, -250, 420))


def build_texture_scene(stage, texture_path: str) -> None:
    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
    UsdGeom.SetStageMetersPerUnit(stage, 1.0)
    quad = UsdGeom.Mesh.Define(stage, "/World/Quad")
    quad.CreatePointsAttr(
        [Gf.Vec3f(-1.5, -1.5, 0), Gf.Vec3f(1.5, -1.5, 0), Gf.Vec3f(1.5, 1.5, 0), Gf.Vec3f(-1.5, 1.5, 0)]
    )
    quad.CreateFaceVertexCountsAttr([4])
    quad.CreateFaceVertexIndicesAttr([0, 1, 2, 3])
    quad.CreateNormalsAttr([Gf.Vec3f(0, 0, 1)] * 4)
    quad.SetNormalsInterpolation(UsdGeom.Tokens.vertex)
    quad.CreateDoubleSidedAttr(True)
    st = UsdGeom.PrimvarsAPI(quad).CreatePrimvar(
        "st", Sdf.ValueTypeNames.TexCoord2fArray, UsdGeom.Tokens.vertex
    )
    st.Set([Gf.Vec2f(0, 0), Gf.Vec2f(1, 0), Gf.Vec2f(1, 1), Gf.Vec2f(0, 1)])
    UsdShade.MaterialBindingAPI(quad.GetPrim()).Bind(
        make_material(stage, "/World/Looks/Check", (1, 1, 1), 0.8, 0.0, texture=texture_path)
    )
    cam = UsdGeom.Camera.Define(stage, "/World/Camera")
    cam.GetFocalLengthAttr().Set(35)
    cam.GetHorizontalApertureAttr().Set(36)
    cam.GetClippingRangeAttr().Set(Gf.Vec2f(0.1, 100))
    UsdGeom.Xformable(cam).AddTranslateOp().Set(Gf.Vec3d(0, 0, 7))
    dome = UsdLux.DomeLight.Define(stage, "/World/Dome")
    dome.GetIntensityAttr().Set(5.0)
    sun = UsdLux.DistantLight.Define(stage, "/World/Sun")
    sun.GetIntensityAttr().Set(5.0)
    UsdGeom.Xformable(sun).AddRotateXYZOp().Set(Gf.Vec3f(-35, -25, 0))


def make_checker(path: str) -> None:
    from PIL import Image

    image = Image.new("RGB", (64, 64), (0, 220, 0))
    for y in range(64):
        for x in range(64):
            if (x // 8 + y // 8) % 2 == 0:
                image.putpixel((x, y), (220, 0, 220))
    image.save(path)


def digest(path: str) -> tuple[str, int]:
    data = open(path, "rb").read()
    return hashlib.sha256(data).hexdigest()[:16], len(data)



# Stage 7: while Remix compiles shader pipelines asynchronously it does not path trace and the
# viewport keeps the previous image (rtx_context.cpp, asyncShaderCompilationActive). A capture
# taken then shows the old frame although the edit has reached HdRemix (HDREMIX_DEBUG_FRAMES shows
# the new scene version). Captures therefore wait until HdRemix reports no compilation in flight
# (hdremix_shadercompilationcount, Linux HdRemix.so), then let the image converge for as many
# frames as the test's fixed waits assume, and print how long that took.
_HDREMIX_COUNT = None


def _hdremix_compile_count():
    global _HDREMIX_COUNT
    if _HDREMIX_COUNT is None:
        import ctypes
        _HDREMIX_COUNT = False
        with open("/proc/self/maps", encoding="utf-8", errors="replace") as maps:
            for line in maps:
                parts = line.split(None, 5)
                if len(parts) == 6 and parts[5].strip().endswith("/HdRemix.so"):
                    fn = getattr(ctypes.CDLL(parts[5].strip()), "hdremix_shadercompilationcount", None)
                    if fn is not None:
                        fn.restype = ctypes.c_int
                        _HDREMIX_COUNT = fn
                    break
    return _HDREMIX_COUNT() if _HDREMIX_COUNT else None


async def wait_shader_compilation(name: str, timeout_frames: int = 3000, settle_frames: int = 40) -> None:
    """Waits while HdRemix compiles shaders. If compilation was in flight, a further
    `settle_frames` path-traced frames follow, the number of frames the test's fixed waits
    normally give the image to converge (temporal accumulation and denoiser history)."""
    if os.environ.get("HDREMIX_TEST_NO_SHADER_WAIT") == "1":  # stage 7 diagnosis: behaviour before the wait
        return
    waited = 0
    zero = 0
    seen_active = False
    while waited < timeout_frames:
        count = _hdremix_compile_count()
        if count is None:
            return
        if count > 0:
            seen_active = True
            zero = 0
        else:
            zero += 1
        if not seen_active or zero >= settle_frames:
            break
        await omni.kit.app.get_app().next_update_async()
        waited += 1
    if seen_active:
        print(f"PROBE shader compilation before {name}: waited {waited} frames ({waited - zero} compiling)")
    if waited >= timeout_frames:
        check(False, f"shaders compiled within {timeout_frames} frames before {name}")

async def capture(viewport, name: str) -> tuple[str, str]:
    await wait_shader_compilation(name)
    path = os.path.join(OUT, name)
    if os.path.exists(path):
        os.remove(path)
    cap = vp_util.capture_viewport_to_file(viewport, path)
    try:
        result = await asyncio.wait_for(cap.wait_for_result(), timeout=30)
    except asyncio.TimeoutError:
        _dump_stacks("capture-timeout")
        raise
    for _ in range(50):
        if os.path.exists(path) and os.path.getsize(path) > 0:
            break
        await asyncio.sleep(0.1)
    if not os.path.exists(path):
        raise RuntimeError(f"capture failed: {name}: {result!r}")
    hash_value, size = digest(path)
    print(f"PROBE capture {name}: {hash_value} {size}")
    return path, hash_value


async def wait_remix_viewport(viewport, context=None, timeout_frames=180) -> bool:
    for _ in range(timeout_frames):
        if viewport is not None and viewport.render_mode == "HdRemixRendererPlugin":
            return True
        await app.next_update_async()
    return viewport is not None and viewport.render_mode == "HdRemixRendererPlugin"


async def main() -> None:
    started = time.time()
    ctx = omni.usd.get_context()
    await ctx.new_stage_async()
    build_main_scene(ctx.get_stage(), 0)
    await frames(20)
    window = vp_util.create_viewport_window("HdRemix Integration", width=640, height=360)
    await frames(20)
    viewport = window.viewport_api if window else None
    if viewport is None:
        check(False, "viewport available")
        return
    viewport.camera_path = "/OmniverseKit_Persp"
    attached = await wait_remix_viewport(viewport, ctx)
    print("PROBE engine", ctx.get_attached_hydra_engine_names(), viewport.hydra_engine, viewport.render_mode)
    check(attached, "viewport uses HdRemixRendererPlugin")
    check("pxr" in ctx.get_attached_hydra_engine_names(), "USD context has attached pxr engine")
    await frames(20)
    _, h1 = await capture(viewport, "before.png")

    stage = ctx.get_stage()
    shader = UsdShade.Shader(stage.GetPrimAtPath("/World/Looks/Cube/PreviewSurface"))
    shader.GetInput("diffuseColor").Set(Gf.Vec3f(0.9, 0.9, 0.05))
    await frames(8)
    _, h2 = await capture(viewport, "material_edit.png")
    check(h1 != h2, "material edit updates the rendered image")

    UsdGeom.Xformable(stage.GetPrimAtPath("/World/Cube")).GetOrderedXformOps()[0].Set(
        Gf.Vec3d(-120, 80, 70)
    )
    await frames(8)
    _, h3 = await capture(viewport, "transform_edit.png")
    check(h2 != h3, "transform edit updates the rendered image")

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
    check(bool(picked), "object picking updates USD selection")

    from lightspeed.hydra.remix.core import RemixRequestQueryType, viewport_api_request_query_hdremix

    results = []
    viewport_api_request_query_hdremix(
        carb.Uint2(x, y),
        lambda path, pos, pixel: results.append(
            (path, tuple(pos) if pos is not None else None, tuple(pixel))
        ),
        request_query_type=RemixRequestQueryType.PATH_AND_WORLDPOS,
    )
    await frames(5)
    print("PROBE query", results)
    check(bool(results) and bool(results[0][0]), "query returns picked path")
    check(bool(results) and results[0][1] is not None, "query returns world position")

    _, h4 = await capture(viewport, "highlight_before.png")
    from lightspeed.hydra.remix.core import hdremix_highlight_paths

    hdremix_highlight_paths(["/World/Cube"])
    await frames(5)
    _, h5 = await capture(viewport, "highlight_after.png")
    check(h4 != h5, "selection highlight changes the rendered image")

    viewport.resolution = (480, 270)
    await frames(12)
    resized_path, h6 = await capture(viewport, "resized.png")
    from PIL import Image

    check(viewport.resolution == (480, 270), "viewport resolution changes")
    check(Image.open(resized_path).size == (480, 270), "capture follows resized viewport")
    viewport.resolution = (640, 360)
    await frames(6)

    stage_b = os.path.join(OUT, "stage_b.usda")
    stage2 = Usd.Stage.CreateNew(stage_b)
    build_main_scene(stage2, 1)
    stage2.Save()
    await ctx.open_stage_async(stage_b)
    await frames(30)
    _, h7 = await capture(viewport, "stage_b.png")
    check(h6 != h7, "opening another stage updates the rendered image")

    texture_path = os.path.join(OUT, "checker.png")
    make_checker(texture_path)
    texture_stage = os.path.join(OUT, "texture_scene.usda")
    stage3 = Usd.Stage.CreateNew(texture_stage)
    build_texture_scene(stage3, texture_path)
    stage3.Save()
    await ctx.open_stage_async(texture_stage)
    viewport.camera_path = "/World/Camera"
    await frames(30)
    texture_shot, h8 = await capture(viewport, "texture_scene.png")
    image = Image.open(texture_shot).convert("RGB")
    pixels = image.load()
    chromatic = 0
    for py in range(0, image.height, 4):
        for px in range(0, image.width, 4):
            r, g, b = pixels[px, py]
            if abs(r - g) > 30 or abs(b - g) > 30:
                chromatic += 1
    print("PROBE texture chromatic samples", chromatic)
    check(chromatic > 1000, "PNG texture is visible in the rendered scene")

    print("PROBE elapsed", round(time.time() - started, 1))
    check(not FAILURES, "all HdRemix integration checks passed")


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
