"""Test zgodnosci delegata HdRemix (Linux) z funkcjami oryginalu Windows.

Renderuje realne sceny przez natywny HdRemix.so (backend `remix`) i sprawdza:
  * materialy MDL Remix: AperturePBR_Opacity (kolor stalej, emisja z
    intensywnoscia), AperturePBR_Translucent (przepuszcza tlo),
  * alpha test MDL z wartosciami calkowitymi (kolejnosc VkCompareOp, jak w
    deserializerze runtime) - audyt W1,
  * holeIndices (UsdGeomMesh),
  * skinning UsdSkel z animacja w czasie (ExtComputation -> punkty).
Wymaga `RTX_VP_OUT`. Uruchomienie:
  RTX_VP_OUT=... tools/run-toolkit.sh --headless --/app/renderer/backend=remix \
      --exec "\"$PWD/tools/tests/hdremix_remix_features_test.py\""
"""

import asyncio
import os

import omni.kit.app
import omni.timeline
import omni.kit.viewport.utility as vp_util
import omni.usd
from pxr import Gf, Sdf, Usd, UsdGeom, UsdLux, UsdRender, UsdShade, UsdSkel, Vt
from PIL import Image, ImageChops, ImageStat

OUT = os.environ.get("RTX_VP_OUT", "/tmp/hdremix_remix_features")
os.makedirs(OUT, exist_ok=True)
app = omni.kit.app.get_app()
FAILURES: list[str] = []


def check(condition: bool, message: str) -> None:
    print(f"PROBE {'PASS' if condition else 'FAIL'}: {message}")
    if not condition:
        FAILURES.append(message)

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



async def frames(count: int) -> None:
    for _ in range(count):
        await app.next_update_async()


def new_stage():
    stage = Usd.Stage.CreateInMemory()
    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
    cam = UsdGeom.Camera.Define(stage, "/World/Camera")
    cam.GetFocalLengthAttr().Set(35.0)
    cam.GetHorizontalApertureAttr().Set(36.0)
    cam.GetClippingRangeAttr().Set(Gf.Vec2f(0.1, 1000.0))
    view = Gf.Matrix4d()
    view.SetLookAt(Gf.Vec3d(0, 0, 8), Gf.Vec3d(0, 0, 0), Gf.Vec3d(0, 1, 0))
    UsdGeom.Xformable(cam).AddTransformOp().Set(view.GetInverse())
    return stage


def add_lighting(stage, dome=1.5, sun=3.0) -> None:
    d = UsdLux.DomeLight.Define(stage, "/World/Dome")
    d.GetIntensityAttr().Set(dome)
    s = UsdLux.DistantLight.Define(stage, "/World/Sun")
    s.GetIntensityAttr().Set(sun)
    UsdGeom.Xformable(s).AddRotateXYZOp().Set(Gf.Vec3f(20.0, -30.0, 0.0))


def quad(stage, path, size=2.0, z=0.0, faces=1):
    """Quad split into `faces` vertical strips (for holeIndices)."""
    mesh = UsdGeom.Mesh.Define(stage, path)
    pts, counts, idx, st = [], [], [], []
    for i in range(faces + 1):
        x = -size + 2 * size * i / faces
        pts += [Gf.Vec3f(x, -size, z), Gf.Vec3f(x, size, z)]
        st += [Gf.Vec2f(i / faces, 0), Gf.Vec2f(i / faces, 1)]
    for i in range(faces):
        a = 2 * i
        counts.append(4)
        idx += [a, a + 2, a + 3, a + 1]
    mesh.CreatePointsAttr(pts)
    mesh.CreateFaceVertexCountsAttr(counts)
    mesh.CreateFaceVertexIndicesAttr(idx)
    mesh.CreateNormalsAttr([Gf.Vec3f(0, 0, 1)] * len(pts))
    mesh.SetNormalsInterpolation(UsdGeom.Tokens.vertex)
    mesh.CreateDoubleSidedAttr(True)
    pv = UsdGeom.PrimvarsAPI(mesh).CreatePrimvar("st", Sdf.ValueTypeNames.TexCoord2fArray, UsdGeom.Tokens.vertex)
    pv.Set(st)
    return mesh


def mdl_material(stage, path, mdl, inputs):
    """Remix MDL material authored like the Toolkit (sourceAsset + subIdentifier)."""
    mat = UsdShade.Material.Define(stage, path)
    sh = UsdShade.Shader.Define(stage, path + "/Shader")
    sh.SetSourceAsset(Sdf.AssetPath(f"{mdl}.mdl"), "mdl")
    sh.SetSourceAssetSubIdentifier(mdl, "mdl")
    for name, (type_name, value) in inputs.items():
        sh.CreateInput(name, type_name).Set(value)
    mat.CreateSurfaceOutput("mdl").ConnectToSource(sh.ConnectableAPI(), "out")
    return mat


def bind(mesh, mat):
    UsdShade.MaterialBindingAPI.Apply(mesh.GetPrim()).Bind(mat)


def mean_rgb(path, box):
    img = Image.open(path).convert("RGB")
    w, h = img.size
    crop = img.crop((int(box[0] * w), int(box[1] * h), int(box[2] * w), int(box[3] * h)))
    return tuple(ImageStat.Stat(crop).mean)


def diff(a, b):
    d = ImageChops.difference(Image.open(a).convert("RGB"), Image.open(b).convert("RGB"))
    hist = d.convert("L").histogram()
    return sum(ImageStat.Stat(d).mean) / 3.0, sum(hist[9:]) / max(sum(hist), 1)


T = Sdf.ValueTypeNames


async def main() -> None:
    ctx = omni.usd.get_context()
    await ctx.new_stage_async()
    window = vp_util.create_viewport_window("HdRemix Remix Features", width=640, height=360)
    await frames(20)
    viewport = window.viewport_api if window else None
    check(viewport is not None, "viewport available")
    if viewport is None:
        return
    from lightspeed.hydra.remix.core import hdremix_set_configvar

    async def render(stage, name, wait=50):
        path = os.path.join(OUT, name + ".usda")
        stage.GetRootLayer().Export(path)
        await ctx.open_stage_async(path)
        await frames(5)
        viewport.camera_path = "/World/Camera"
        hdremix_set_configvar("rtx.stochasticAlphaBlendOpacityThreshold", "0")
        for _ in range(120):
            if viewport.render_mode == "HdRemixRendererPlugin":
                break
            await app.next_update_async()
        await frames(wait)
        return await capture(name)

    async def capture(name):
        await wait_shader_compilation(name)
        out = os.path.join(OUT, name + ".png")
        if os.path.exists(out):
            os.remove(out)
        cap = vp_util.capture_viewport_to_file(viewport, out)
        try:
            await asyncio.wait_for(cap.wait_for_result(), timeout=30)
        except asyncio.TimeoutError:
            _dump_stacks("capture-timeout")
            raise
        for _ in range(50):
            if os.path.exists(out) and os.path.getsize(out) > 0:
                break
            await asyncio.sleep(0.1)
        check(os.path.exists(out), f"capture {name}")
        return out

    center = (0.42, 0.40, 0.58, 0.60)

    # ---- AperturePBR_Opacity: constant albedo
    stage = new_stage()
    add_lighting(stage)
    q = quad(stage, "/World/Quad")
    bind(q, mdl_material(stage, "/World/Looks/Red", "AperturePBR_Opacity", {
        "diffuse_color_constant": (T.Color3f, Gf.Vec3f(0.9, 0.05, 0.05)),
        "reflection_roughness_constant": (T.Float, 0.8)}))
    red = await render(stage, "mdl_opaque_red")
    r, g, b = mean_rgb(red, center)
    check(r > g + 25 and r > b + 25, f"AperturePBR_Opacity diffuse_color_constant renders red ({r:.0f},{g:.0f},{b:.0f})")

    # ---- Emission: intensity is passed through (not binarized). Both quads
    # are in one frame, so auto exposure affects them equally.
    stage = new_stage()
    add_lighting(stage, dome=0.3, sun=0.0)
    for name, level, x in (("Low", 0.5, -1.6), ("High", 8.0, 1.6)):
        q = quad(stage, f"/World/{name}", size=1.2)
        UsdGeom.Xformable(q).AddTranslateOp().Set(Gf.Vec3d(x, 0, 0))
        bind(q, mdl_material(stage, f"/World/Looks/{name}", "AperturePBR_Opacity", {
            "diffuse_color_constant": (T.Color3f, Gf.Vec3f(0.02, 0.02, 0.02)),
            "enable_emission": (T.Bool, True),
            "emissive_color_constant": (T.Color3f, Gf.Vec3f(0.1, 1.0, 0.1)),
            "emissive_intensity": (T.Float, level)}))
    shot = await render(stage, "mdl_emissive_levels")
    low = mean_rgb(shot, (0.22, 0.42, 0.32, 0.58))
    high = mean_rgb(shot, (0.68, 0.42, 0.78, 0.58))
    check(high[1] > low[1] + 15, f"emissive_intensity scales emission (0.5 -> {low}, 8.0 -> {high})")

    # ---- AperturePBR_Translucent: blue backdrop visible through the glass
    renders = {}
    for kind in ("opaque", "translucent"):
        stage = new_stage()
        add_lighting(stage)
        back = quad(stage, "/World/Back", size=3.5, z=-2.0)
        bind(back, mdl_material(stage, "/World/Looks/Blue", "AperturePBR_Opacity", {
            "diffuse_color_constant": (T.Color3f, Gf.Vec3f(0.05, 0.1, 0.9))}))
        front = quad(stage, "/World/Front", size=1.5, z=0.5)
        if kind == "opaque":
            mat = mdl_material(stage, "/World/Looks/Front", "AperturePBR_Opacity", {
                "diffuse_color_constant": (T.Color3f, Gf.Vec3f(0.8, 0.8, 0.8))})
        else:
            mat = mdl_material(stage, "/World/Looks/Front", "AperturePBR_Translucent", {
                "ior_constant": (T.Float, 1.05),
                "transmittance_color": (T.Color3f, Gf.Vec3f(0.98, 0.98, 0.98)),
                "thin_walled": (T.Bool, True),
                "thin_wall_thickness": (T.Float, 0.01)})
        bind(front, mat)
        renders[kind] = mean_rgb(await render(stage, f"mdl_{kind}_front"), center)
    o, t = renders["opaque"], renders["translucent"]
    check(t[2] - t[0] > (o[2] - o[0]) + 20,
          f"AperturePBR_Translucent transmits the blue backdrop (opaque {o}, translucent {t})")

    # ---- Alpha test with integer AlphaTestType (VkCompareOp order)
    tex = os.path.join(OUT, "alpha_half.png")
    img = Image.new("RGBA", (64, 64))
    px = img.load()
    for y in range(64):
        for x in range(64):
            px[x, y] = (230, 30, 30, 0 if x < 32 else 255)
    img.save(tex)
    alpha = {}
    for name, test_type in (("greater", 4), ("always", 7)):
        stage = new_stage()
        add_lighting(stage)
        back = quad(stage, "/World/Back", size=3.5, z=-2.0)
        bind(back, mdl_material(stage, "/World/Looks/Back", "AperturePBR_Opacity", {
            "diffuse_color_constant": (T.Color3f, Gf.Vec3f(0.05, 0.6, 0.05))}))
        q = quad(stage, "/World/Quad")
        bind(q, mdl_material(stage, "/World/Looks/Cut", "AperturePBR_Opacity", {
            "diffuse_texture": (T.Asset, Sdf.AssetPath(tex)),
            "use_legacy_alpha_state": (T.Bool, False),
            "blend_enabled": (T.Bool, False),
            "alpha_test_type": (T.Int, test_type),
            "alpha_test_reference_value": (T.Float, 0.5)}))
        alpha[name] = mean_rgb(await render(stage, f"mdl_alpha_{name}"), (0.30, 0.40, 0.45, 0.60))
    g_cut, g_all = alpha["greater"], alpha["always"]
    check(g_cut[1] > g_cut[0] + 20, f"alpha_test_type=Greater (4) cuts the transparent half {g_cut}")
    check(g_all[1] < g_cut[1] - 20, f"alpha_test_type=Always (7) keeps the transparent half {g_all}")

    # ---- holeIndices
    holes = {}
    for name, hole in (("full", None), ("hole", 0)):
        stage = new_stage()
        add_lighting(stage)
        back = quad(stage, "/World/Back", size=3.5, z=-2.0)
        bind(back, mdl_material(stage, "/World/Looks/Back", "AperturePBR_Opacity", {
            "diffuse_color_constant": (T.Color3f, Gf.Vec3f(0.05, 0.1, 0.9))}))
        q = quad(stage, "/World/Quad", faces=2)
        if hole is not None:
            q.CreateHoleIndicesAttr([hole])
        bind(q, mdl_material(stage, "/World/Looks/Front", "AperturePBR_Opacity", {
            "diffuse_color_constant": (T.Color3f, Gf.Vec3f(0.9, 0.05, 0.05))}))
        holes[name] = mean_rgb(await render(stage, f"holes_{name}"), (0.36, 0.40, 0.46, 0.60))
    check(holes["full"][0] > holes["full"][2] + 20, f"face 0 renders without holeIndices {holes['full']}")
    check(holes["hole"][2] > holes["hole"][0] + 20, f"holeIndices removes face 0 {holes['hole']}")

    # ---- UsdSkel skinning + animation
    stage = new_stage()
    add_lighting(stage)
    stage.SetStartTimeCode(0)
    stage.SetEndTimeCode(10)
    root = UsdSkel.Root.Define(stage, "/World/Skel")
    skel = UsdSkel.Skeleton.Define(stage, "/World/Skel/Skeleton")
    skel.CreateJointsAttr(["root"])
    skel.CreateBindTransformsAttr(Vt.Matrix4dArray([Gf.Matrix4d(1.0)]))
    skel.CreateRestTransformsAttr(Vt.Matrix4dArray([Gf.Matrix4d(1.0)]))
    anim = UsdSkel.Animation.Define(stage, "/World/Skel/Anim")
    anim.CreateJointsAttr(["root"])
    anim.CreateRotationsAttr(Vt.QuatfArray([Gf.Quatf(1, 0, 0, 0)]))
    anim.CreateScalesAttr(Vt.Vec3hArray([Gf.Vec3h(1, 1, 1)]))
    tr = anim.CreateTranslationsAttr()
    tr.Set(Vt.Vec3fArray([Gf.Vec3f(-2.5, 0, 0)]), 0)
    tr.Set(Vt.Vec3fArray([Gf.Vec3f(2.5, 0, 0)]), 10)
    UsdSkel.BindingAPI.Apply(skel.GetPrim()).CreateAnimationSourceRel().SetTargets([anim.GetPath()])
    mesh = quad(stage, "/World/Skel/Mesh", size=1.0)
    binding = UsdSkel.BindingAPI.Apply(mesh.GetPrim())
    binding.CreateSkeletonRel().SetTargets([skel.GetPath()])
    binding.CreateJointIndicesPrimvar(True, 1).Set([0])
    binding.CreateJointWeightsPrimvar(True, 1).Set([1.0])
    binding.CreateGeomBindTransformAttr().Set(Gf.Matrix4d(1.0))
    bind(mesh, mdl_material(stage, "/World/Looks/Skin", "AperturePBR_Opacity", {
        "diffuse_color_constant": (T.Color3f, Gf.Vec3f(0.9, 0.05, 0.05))}))
    timeline = omni.timeline.get_timeline_interface()
    timeline.set_current_time(0.0)
    left_img = await render(stage, "skel_t0")
    timeline.set_current_time(10.0 / max(stage.GetTimeCodesPerSecond(), 1.0))
    await frames(60)
    right_img = await capture("skel_t10")
    left_l = mean_rgb(left_img, (0.15, 0.40, 0.35, 0.60))
    left_r = mean_rgb(right_img, (0.15, 0.40, 0.35, 0.60))
    right_r = mean_rgb(right_img, (0.65, 0.40, 0.85, 0.60))
    check(left_l[0] - max(left_l[1], left_l[2]) > 20, f"skinned mesh at t=0 is on the left {left_l}")
    def redness(c):  # noqa: F811
        return c[0] - max(c[1], c[2])
    check(redness(right_r) > 20 and redness(left_r) < redness(left_l) - 20,
          f"skinned mesh follows the UsdSkel animation to the right (left {left_r}, right {right_r})")

    # ---- Captured draw call alpha state (_remix_metadata:* primvars) with
    # use_legacy_alpha_state: the game's alpha test comes from the mesh.
    legacy = {}
    # Remix decides the legacy alpha test from the compare op (Always = off),
    # which is what the capture exporter writes for a disabled test.
    for name, test_enabled in (("legacy_test", True), ("legacy_off", False)):
        stage = new_stage()
        add_lighting(stage)
        back = quad(stage, "/World/Back", size=3.5, z=-2.0)
        bind(back, mdl_material(stage, "/World/Looks/Back", "AperturePBR_Opacity", {
            "diffuse_color_constant": (T.Color3f, Gf.Vec3f(0.05, 0.6, 0.05))}))
        q = quad(stage, "/World/Quad")
        pv = UsdGeom.PrimvarsAPI(q)
        meta = {
            "alphaTestEnabled": (T.Bool, test_enabled),
            "alphaTestReferenceValue": (T.UInt, 128),
            "alphaTestCompareOp": (T.UInt, 4 if test_enabled else 7),  # GREATER / ALWAYS
            "alphaBlendEnabled": (T.Bool, False),
            "textureColorOperation": (T.UInt, 1),    # SelectArg1
            "textureColorArg1Source": (T.UInt, 1),   # Texture
            "textureAlphaOperation": (T.UInt, 1),
            "textureAlphaArg1Source": (T.UInt, 1),
            "writeMask": (T.UInt, 15),
        }
        for key, (type_name, value) in meta.items():
            pv.CreatePrimvar("_remix_metadata:" + key, type_name, UsdGeom.Tokens.constant).Set(value)
        bind(q, mdl_material(stage, "/World/Looks/Legacy", "AperturePBR_Opacity", {
            "diffuse_texture": (T.Asset, Sdf.AssetPath(tex)),
            "use_legacy_alpha_state": (T.Bool, True)}))
        legacy[name] = mean_rgb(await render(stage, f"legacy_alpha_{name}"), (0.30, 0.40, 0.45, 0.60))
    l_cut, l_off = legacy["legacy_test"], legacy["legacy_off"]
    check(l_cut[1] > l_cut[0] + 20, f"_remix_metadata alpha test (Greater 128) cuts the transparent half {l_cut}")
    check(l_off[1] < l_cut[1] - 20, f"_remix_metadata without alpha test keeps the transparent half {l_off}")

    # ---- remix:remix_config on the render settings prim (captured rtx.* options)
    cfg = {}
    for name, config in (("plain", None), ("dark", ["rtx.opaqueMaterial.albedoScale = 0.05"])):
        stage = new_stage()
        add_lighting(stage)
        q = quad(stage, "/World/Quad")
        bind(q, mdl_material(stage, "/World/Looks/Red", "AperturePBR_Opacity", {
            "diffuse_color_constant": (T.Color3f, Gf.Vec3f(0.9, 0.05, 0.05))}))
        # Captures keep their rtx.* options on a UsdRenderSettings prim at
        # /remix_settings (lightspeed.trex.capture.core.shared).
        settings = UsdRender.Settings.Define(stage, "/remix_settings")
        if config is not None:
            settings.GetPrim().CreateAttribute("remix:remix_config", T.StringArray, custom=True).Set(config)
        cfg[name] = mean_rgb(await render(stage, f"remix_config_{name}"), (0.40, 0.40, 0.60, 0.60))
    from lightspeed.hydra.remix.core import hdremix_set_configvar
    hdremix_set_configvar("rtx.opaqueMaterial.albedoScale", "1")
    # Scaling the albedo down removes most of the red diffuse response (the
    # bright sky still lights the quad, so compare saturation, not brightness).
    red_plain = cfg["plain"][0] - max(cfg["plain"][1], cfg["plain"][2])
    red_dark = cfg["dark"][0] - max(cfg["dark"][1], cfg["dark"][2])
    check(red_plain - red_dark > 20,
          f"remix:remix_config applies captured rtx options (plain {cfg['plain']}, albedoScale 0.05 {cfg['dark']})")

    # ---- displayColor on a mesh without a bound material
    stage = new_stage()
    add_lighting(stage)
    q = quad(stage, "/World/Quad")
    q.CreateDisplayColorPrimvar(UsdGeom.Tokens.constant).Set([Gf.Vec3f(0.05, 0.1, 0.9)])
    dc = mean_rgb(await render(stage, "display_color"), (0.40, 0.40, 0.60, 0.60))
    check(dc[2] - max(dc[0], dc[1]) > 30, f"displayColor colours an unbound mesh {dc}")

    check(not FAILURES, "all HdRemix Remix-compatibility checks passed")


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
