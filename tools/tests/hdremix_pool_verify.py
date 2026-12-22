"""Stage 9: verification of the HdRemix device pool (run inside the Toolkit with --exec).

The same sequence runs once with the pool off and once with it on (run_hdremix_pool_verify.sh);
the driver compares the captures of the two runs. Absolute checks here (PROBE PASS/FAIL):

  ids        two scenes with identical prim, material and texture paths but different texture
             content (the second one's texture file sits in another directory under the same
             name): the second scene must show its own texture, early and converged
  history    early frame right after switching between those scenes: no trace of the previous one
  features   animation (time samples, timeline playing), sphere/distant/dome lights, particles
  resolution 1920x1080 and 960x540 viewports render
  backend    Storm -> HdRemix -> renders the same scene again
  projects   two real captured projects alternately; the first project again matches its first render
  reopen     N reopens of the same project (default 100), every 10th captured and compared to the first
Environment: POOLV_OUT, POOLV_PROJECT_A, POOLV_PROJECT_B, POOLV_REOPENS.
"""

import asyncio
import os
import time
import traceback

import carb
import omni.kit.app
import omni.timeline
import omni.usd
import omni.kit.viewport.utility as vp_util
from PIL import Image, ImageChops, ImageStat
from pxr import Gf, Sdf, Usd, UsdGeom, UsdLux, UsdShade

APP = omni.kit.app.get_app()
OUT = os.environ["POOLV_OUT"]
PROJECT_A = os.environ.get("POOLV_PROJECT_A", "")
PROJECT_B = os.environ.get("POOLV_PROJECT_B", "")
REOPENS = int(os.environ.get("POOLV_REOPENS", "100"))
os.makedirs(OUT, exist_ok=True)
FAILURES = []


def check(ok, message):
    print(f"PROBE {'PASS' if ok else 'FAIL'}: {message}", flush=True)
    if not ok:
        FAILURES.append(message)


async def frames(n):
    for _ in range(n):
        await APP.next_update_async()


_count_fn = None


def compile_count():
    global _count_fn
    if _count_fn is None:
        import ctypes
        with open("/proc/self/maps", encoding="utf-8", errors="replace") as maps:
            for line in maps:
                parts = line.split(None, 5)
                if len(parts) == 6 and parts[5].strip().endswith("/HdRemix.so"):
                    _count_fn = getattr(ctypes.CDLL(parts[5].strip()), "hdremix_shadercompilationcount", None)
                    if _count_fn is not None:
                        _count_fn.restype = ctypes.c_int
                    break
    return _count_fn() if _count_fn is not None else 0


async def wait_compiled(limit=4000):
    zero = 0
    for _ in range(limit):
        zero = zero + 1 if compile_count() == 0 else 0
        if zero >= 3:
            return
        await APP.next_update_async()


async def capture(viewport, name, settle=0):
    await wait_compiled()
    await frames(settle)
    path = os.path.join(OUT, name)
    if os.path.exists(path):
        os.remove(path)
    cap = vp_util.capture_viewport_to_file(viewport, path)
    await asyncio.wait_for(cap.wait_for_result(), timeout=60)
    for _ in range(100):
        if os.path.exists(path) and os.path.getsize(path) > 0:
            break
        await asyncio.sleep(0.05)
    print(f"PROBE capture {name}", flush=True)
    return path


def region_mean(path, box):
    img = Image.open(path).convert("RGB")
    w, h = img.size
    return ImageStat.Stat(img.crop((int(box[0] * w), int(box[1] * h), int(box[2] * w), int(box[3] * h)))).mean


def mean_diff(a, b):
    ia, ib = Image.open(a).convert("RGB"), Image.open(b).convert("RGB")
    if ia.size != ib.size:
        return 255.0
    return sum(ImageStat.Stat(ImageChops.difference(ia, ib)).mean) / 3


def camera(stage, eye, target):
    cam = UsdGeom.Camera.Define(stage, "/World/Camera")
    cam.GetFocalLengthAttr().Set(35.0)
    cam.GetHorizontalApertureAttr().Set(36.0)
    cam.GetClippingRangeAttr().Set(Gf.Vec2f(0.1, 1000.0))
    view = Gf.Matrix4d()
    view.SetLookAt(Gf.Vec3d(*eye), Gf.Vec3d(*target), Gf.Vec3d(0, 1, 0))
    UsdGeom.Xformable(cam).AddTransformOp().Set(view.GetInverse())


def lighting(stage, dome=1.5, sun=3.0):
    d = UsdLux.DomeLight.Define(stage, "/World/Dome")
    d.GetIntensityAttr().Set(dome)
    s = UsdLux.DistantLight.Define(stage, "/World/Sun")
    s.GetIntensityAttr().Set(sun)
    UsdGeom.Xformable(s).AddRotateXYZOp().Set(Gf.Vec3f(20.0, -30.0, 0.0))


def textured_material(stage, path, tex_path):
    mat = UsdShade.Material.Define(stage, path)
    sh = UsdShade.Shader.Define(stage, path + "/PreviewSurface")
    sh.CreateIdAttr("UsdPreviewSurface")
    sh.CreateInput("roughness", Sdf.ValueTypeNames.Float).Set(0.6)
    tex = UsdShade.Shader.Define(stage, path + "/Albedo")
    tex.CreateIdAttr("UsdUVTexture")
    tex.CreateInput("file", Sdf.ValueTypeNames.Asset).Set(Sdf.AssetPath(tex_path))
    tex.CreateInput("sourceColorSpace", Sdf.ValueTypeNames.Token).Set("sRGB")
    st = UsdShade.Shader.Define(stage, path + "/ST")
    st.CreateIdAttr("UsdPrimvarReader_float2")
    st.CreateInput("varname", Sdf.ValueTypeNames.Token).Set("st")
    tex.CreateInput("st", Sdf.ValueTypeNames.Float2).ConnectToSource(st.ConnectableAPI(), "result")
    sh.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).ConnectToSource(tex.ConnectableAPI(), "rgb")
    mat.CreateSurfaceOutput().ConnectToSource(sh.ConnectableAPI(), "surface")
    return mat


def color_material(stage, path, diffuse, emissive=None, opacity=1.0):
    mat = UsdShade.Material.Define(stage, path)
    sh = UsdShade.Shader.Define(stage, path + "/PreviewSurface")
    sh.CreateIdAttr("UsdPreviewSurface")
    sh.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).Set(Gf.Vec3f(*diffuse))
    sh.CreateInput("roughness", Sdf.ValueTypeNames.Float).Set(0.5)
    sh.CreateInput("opacity", Sdf.ValueTypeNames.Float).Set(opacity)
    if emissive:
        sh.CreateInput("emissiveColor", Sdf.ValueTypeNames.Color3f).Set(Gf.Vec3f(*emissive))
    mat.CreateSurfaceOutput().ConnectToSource(sh.ConnectableAPI(), "surface")
    return mat


def quad(stage, path, size=2.0):
    mesh = UsdGeom.Mesh.Define(stage, path)
    mesh.CreatePointsAttr([Gf.Vec3f(-size, -size, 0), Gf.Vec3f(size, -size, 0), Gf.Vec3f(size, size, 0), Gf.Vec3f(-size, size, 0)])
    mesh.CreateFaceVertexCountsAttr([4])
    mesh.CreateFaceVertexIndicesAttr([0, 1, 2, 3])
    mesh.CreateNormalsAttr([Gf.Vec3f(0, 0, 1)] * 4)
    mesh.SetNormalsInterpolation(UsdGeom.Tokens.vertex)
    st = UsdGeom.PrimvarsAPI(mesh).CreatePrimvar("st", Sdf.ValueTypeNames.TexCoord2fArray, UsdGeom.Tokens.vertex)
    st.Set([Gf.Vec2f(0, 0), Gf.Vec2f(1, 0), Gf.Vec2f(1, 1), Gf.Vec2f(0, 1)])
    return mesh


def write_id_scene(name, color):
    """Scene with fixed prim/material paths; the texture is <name>/tex/albedo.png (same file name)."""
    d = os.path.join(OUT, name)
    os.makedirs(os.path.join(d, "tex"), exist_ok=True)
    Image.new("RGB", (64, 64), color).save(os.path.join(d, "tex", "albedo.png"))
    stage = Usd.Stage.CreateInMemory()
    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
    camera(stage, (0, 0, 6), (0, 0, 0))
    lighting(stage)
    q = quad(stage, "/World/Panel")
    UsdShade.MaterialBindingAPI(q.GetPrim()).Bind(textured_material(stage, "/World/Looks/Panel", "./tex/albedo.png"))
    path = os.path.join(d, "scene.usda")
    stage.GetRootLayer().Export(path)
    return path


def write_feature_scene():
    stage = Usd.Stage.CreateInMemory()
    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
    stage.SetStartTimeCode(0)
    stage.SetEndTimeCode(240)
    stage.SetTimeCodesPerSecond(24)
    camera(stage, (0, 1, 10), (0, 0, 0))
    lighting(stage, 0.4, 1.0)
    floor = UsdGeom.Cube.Define(stage, "/World/Floor")
    floor.GetSizeAttr().Set(1.0)
    UsdGeom.Xformable(floor).AddScaleOp().Set(Gf.Vec3f(12, 0.1, 12))
    UsdGeom.Xformable(floor).AddTranslateOp(opSuffix="pos").Set(Gf.Vec3d(0, -15, 0))
    UsdShade.MaterialBindingAPI(floor.GetPrim()).Bind(color_material(stage, "/World/Looks/Floor", (0.6, 0.6, 0.6)))
    box = UsdGeom.Cube.Define(stage, "/World/Box")
    box.GetSizeAttr().Set(1.5)
    op = UsdGeom.Xformable(box).AddTranslateOp()
    op.Set(Gf.Vec3d(-3, 0, 0), 0)
    op.Set(Gf.Vec3d(3, 0, 0), 240)
    UsdShade.MaterialBindingAPI(box.GetPrim()).Bind(color_material(stage, "/World/Looks/Box", (0.1, 0.3, 0.9)))
    sphere = UsdLux.SphereLight.Define(stage, "/World/Bulb")
    sphere.GetIntensityAttr().Set(30000.0)
    sphere.GetRadiusAttr().Set(0.3)
    sphere.GetColorAttr().Set(Gf.Vec3f(1.0, 0.2, 0.1))
    UsdGeom.Xformable(sphere).AddTranslateOp().Set(Gf.Vec3d(0, 3, 2))
    emitter = quad(stage, "/World/Emitter", 0.8)
    UsdGeom.Xformable(emitter).AddTranslateOp().Set(Gf.Vec3d(0, -2.5, 0))
    UsdShade.MaterialBindingAPI(emitter.GetPrim()).Bind(
        color_material(stage, "/World/Looks/Particle", (1.0, 0.8, 0.1), emissive=(2.0, 1.6, 0.2), opacity=0.8))
    p = emitter.GetPrim()
    for name, typ, value in (
            ("maxNumParticles", Sdf.ValueTypeNames.Int, 300), ("spawnRatePerSecond", Sdf.ValueTypeNames.Float, 40.0),
            ("minTimeToLive", Sdf.ValueTypeNames.Float, 3.0), ("maxTimeToLive", Sdf.ValueTypeNames.Float, 4.0),
            ("initialVelocityFromNormal", Sdf.ValueTypeNames.Float, 0.5),
            ("initialVelocityConeAngleDegrees", Sdf.ValueTypeNames.Float, 30.0),
            ("minSpawnSize", Sdf.ValueTypeNames.Float2, Gf.Vec2f(0.2, 0.2)), ("maxSpawnSize", Sdf.ValueTypeNames.Float2, Gf.Vec2f(0.3, 0.3)),
            ("hideEmitter", Sdf.ValueTypeNames.Bool, True), ("billboardType", Sdf.ValueTypeNames.Token, "FaceCamera_Spherical")):
        p.CreateAttribute(f"primvars:particle:{name}", typ).Set(value)
    path = os.path.join(OUT, "features.usda")
    stage.GetRootLayer().Export(path)
    return path


async def main():
    ctx = omni.usd.get_context()
    await ctx.new_stage_async()
    window = vp_util.create_viewport_window("Pool Verify", width=1280, height=720)
    await frames(20)
    viewport = window.viewport_api
    viewport.resolution = (1280, 720)

    async def open_scene(path, camera_path="/World/Camera"):
        t0 = time.perf_counter()
        await ctx.open_stage_async(path)
        await frames(3)
        if camera_path:
            viewport.camera_path = camera_path
        if viewport.render_mode != "HdRemixRendererPlugin":
            viewport.set_hd_engine("pxr", "HdRemixRendererPlugin")
        for _ in range(240):
            if viewport.render_mode == "HdRemixRendererPlugin":
                break
            await APP.next_update_async()
        return time.perf_counter() - t0

    # ids + history
    red = write_id_scene("ids_red", (220, 30, 30))
    blue = write_id_scene("ids_blue", (30, 60, 220))
    await open_scene(red)
    r_late = await capture(viewport, "ids_red_late.png", 120)
    await open_scene(blue)
    b_early = await capture(viewport, "ids_blue_early.png", 2)
    b_late = await capture(viewport, "ids_blue_late.png", 120)
    box = (0.4, 0.35, 0.6, 0.65)
    rm, be, bl = region_mean(r_late, box), region_mean(b_early, box), region_mean(b_late, box)
    print(f"PROBE ids means red_late={[round(v) for v in rm]} blue_early={[round(v) for v in be]} blue_late={[round(v) for v in bl]}", flush=True)
    check(rm[0] > rm[2] + 30, "first scene shows its (red) texture")
    check(bl[2] > bl[0] + 30, "second scene with identical paths shows its own (blue) texture")
    check(be[2] > be[0], "early frame of the second scene shows no red texture from the first scene")
    await open_scene(red)
    r2 = await capture(viewport, "ids_red_again.png", 120)
    check(region_mean(r2, box)[0] > region_mean(r2, box)[2] + 30, "switching back shows the red texture again")

    # features: animation, lights, particles
    await open_scene(write_feature_scene())
    tl = omni.timeline.get_timeline_interface()
    tl.set_current_time(0.0)
    tl.play()
    f1 = await capture(viewport, "features_t1.png", 60)
    await frames(90)
    f2 = await capture(viewport, "features_t2.png", 0)
    tl.stop()
    d = mean_diff(f1, f2)
    print(f"PROBE features animation diff={d:.2f}", flush=True)
    check(d > 1.0, "animation and particles change the image over time")
    # light: the sphere light changes colour (red -> blue); the image must follow
    stage = ctx.get_stage()
    UsdLux.SphereLight(stage.GetPrimAtPath("/World/Bulb")).GetColorAttr().Set(Gf.Vec3f(0.1, 0.2, 1.0))
    f3 = await capture(viewport, "features_light_blue.png", 90)
    red_m, blue_m = region_mean(f2, (0, 0, 1, 1)), region_mean(f3, (0, 0, 1, 1))
    print(f"PROBE features light red={[round(v, 1) for v in red_m]} blue={[round(v, 1) for v in blue_m]}", flush=True)
    check((red_m[0] - red_m[2]) > (blue_m[0] - blue_m[2]) + 1.0, "sphere light colour change reaches the image")

    # resolution
    for res, name in (((1920, 1080), "res_1920.png"), ((960, 540), "res_960.png")):
        viewport.resolution = res
        await frames(30)
        p = await capture(viewport, name, 60)
        size = Image.open(p).size
        check(size == res and sum(region_mean(p, (0, 0, 1, 1))) > 10, f"viewport {res[0]}x{res[1]} renders ({size})")
    viewport.resolution = (1280, 720)
    await frames(30)

    # backend
    await open_scene(red)
    viewport.set_hd_engine("pxr", "HdStormRendererPlugin")
    await frames(60)
    await capture(viewport, "backend_storm.png", 0)
    viewport.set_hd_engine("pxr", "HdRemixRendererPlugin")
    await frames(30)
    back = await capture(viewport, "backend_remix_again.png", 120)
    check(mean_diff(back, r_late) < 8.0, "HdRemix after Storm renders the scene as before")

    # real projects
    if PROJECT_A and PROJECT_B:
        await open_scene(PROJECT_A, camera_path=None)
        a1 = await capture(viewport, "project_a_1.png", 120)
        await open_scene(PROJECT_B, camera_path=None)
        await capture(viewport, "project_b_1.png", 120)
        await open_scene(PROJECT_A, camera_path=None)
        a2 = await capture(viewport, "project_a_2.png", 120)
        check(mean_diff(a1, a2) < 8.0, f"project A after project B matches its first render (diff {mean_diff(a1, a2):.2f})")
        times = []
        worst = 0.0
        for i in range(REOPENS):
            times.append(await open_scene(PROJECT_A, camera_path=None))
            if (i + 1) % 10 == 0:
                p = await capture(viewport, f"reopen_{i + 1:03d}.png", 120)
                worst = max(worst, mean_diff(a1, p))
            else:
                await wait_compiled()
                await frames(10)
        times.sort()
        print(f"PROBE reopen count={REOPENS} open_s p50={times[len(times) // 2]:.2f} max={times[-1]:.2f} worst_diff={worst:.2f}", flush=True)
        check(worst < 8.0, f"{REOPENS} reopens render like the first open (worst diff {worst:.2f})")


async def safe_main():
    try:
        await main()
    except Exception:  # noqa: BLE001
        traceback.print_exc()
        check(False, "exception")
    print(f"POOLV RESULT {'PASS' if not FAILURES else 'FAIL'} ({len(FAILURES)} failures)", flush=True)
    APP.post_uncancellable_quit(0 if not FAILURES else 1)


asyncio.ensure_future(safe_main())
