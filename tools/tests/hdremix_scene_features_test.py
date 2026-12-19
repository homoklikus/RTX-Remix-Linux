"""Test funkcji sceny HdRemix na delegacie natywnym (backend `remix`).

Sprawdza realnym renderem: alpha test/opacity/przezroczystosc, mapy PBR
(normal/roughness/metallic/emissive), tekstury DDS/KMG, hot reload pliku
tekstury, kategorie Remix, system czasteczkowy, instancjonowanie
(PointInstancer) oraz typy swiatel. Wymaga `RTX_VP_OUT`.
"""

import asyncio
import hashlib
import math
import os
import struct
import time

import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd
from pxr import Gf, Sdf, Usd, UsdGeom, UsdLux, UsdShade
from PIL import Image, ImageChops, ImageStat

OUT = os.environ.get("RTX_VP_OUT", "/tmp")
os.makedirs(OUT, exist_ok=True)
app = omni.kit.app.get_app()
FAILURES: list[str] = []


def check(condition: bool, message: str) -> None:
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


def make_checker(path: str, c1, c2, size: int = 64, cell: int = 8, mode: str = "RGB") -> None:
    image = Image.new(mode, (size, size))
    px = image.load()
    for y in range(size):
        for x in range(size):
            px[x, y] = c2 if (x // cell + y // cell) % 2 == 0 else c1
    image.save(path)


def write_kmg(path: str, image: Image.Image, srgb: bool = True) -> None:
    rgba = image.convert("RGBA")
    w, h = rgba.size
    magic = bytes([0xAB, 0x4B, 0x49, 0x4D, 0x20, 0x31, 0x31, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A])
    fmt = 43 if srgb else 37  # gli FORMAT_RGBA8_SRGB_PACK8 / UNORM
    header = struct.pack("<I", 0x04030201)
    header += struct.pack("<I", fmt)
    header += struct.pack("<I", 2)  # TARGET_2D
    header += struct.pack("<IIII", 1, 2, 3, 4)  # swizzle R G B A
    header += struct.pack("<II", w, h)
    header += struct.pack("<IIIII", 1, 1, 1, 1, 0)  # depth layers levels faces mips
    header += struct.pack("<II", 0, 0)  # base/max level
    with open(path, "wb") as f:
        f.write(magic + header + rgba.tobytes())


def make_dds(path: str, image: Image.Image) -> None:
    """Minimal uncompressed BGRA8 DDS (DDPF_RGB | DDPF_ALPHAPIXELS)."""
    rgba = image.convert("RGBA")
    w, h = rgba.size
    bgra = bytearray()
    data = rgba.tobytes()
    for i in range(0, len(data), 4):
        bgra += bytes((data[i + 2], data[i + 1], data[i], data[i + 3]))
    header = bytearray(128)
    header[0:4] = b"DDS "
    struct.pack_into("<I", header, 4, 124)
    struct.pack_into("<I", header, 8, 0x1 | 0x2 | 0x4 | 0x8 | 0x1000 | 0x10000)
    struct.pack_into("<I", header, 12, h)
    struct.pack_into("<I", header, 16, w)
    struct.pack_into("<I", header, 20, w * 4)
    struct.pack_into("<I", header, 28, 1)
    struct.pack_into("<I", header, 76, 32)
    struct.pack_into("<I", header, 80, 0x41)  # DDPF_RGB | DDPF_ALPHAPIXELS
    struct.pack_into("<I", header, 88, 32)
    struct.pack_into("<I", header, 92, 0x00FF0000)  # R
    struct.pack_into("<I", header, 96, 0x0000FF00)  # G
    struct.pack_into("<I", header, 100, 0x000000FF)  # B
    struct.pack_into("<I", header, 104, 0xFF000000)  # A
    struct.pack_into("<I", header, 108, 0x1000)  # DDSCAPS_TEXTURE
    with open(path, "wb") as f:
        f.write(header)
        f.write(bgra)


def look_at_camera(stage, path: str, eye, target, up=(0, 1, 0)) -> UsdGeom.Camera:
    cam = UsdGeom.Camera.Define(stage, path)
    cam.GetFocalLengthAttr().Set(35.0)
    cam.GetHorizontalApertureAttr().Set(36.0)
    cam.GetClippingRangeAttr().Set(Gf.Vec2f(0.1, 1000.0))
    view = Gf.Matrix4d()
    view.SetLookAt(Gf.Vec3d(*eye), Gf.Vec3d(*target), Gf.Vec3d(*up))
    UsdGeom.Xformable(cam).AddTransformOp().Set(view.GetInverse())
    return cam


def add_lighting(stage, dome_intensity=1.8, sun_intensity=3.0) -> None:
    dome = UsdLux.DomeLight.Define(stage, "/World/Dome")
    dome.GetIntensityAttr().Set(dome_intensity)
    dome.GetColorAttr().Set(Gf.Vec3f(0.9, 0.95, 1.0))
    sun = UsdLux.DistantLight.Define(stage, "/World/Sun")
    sun.GetIntensityAttr().Set(sun_intensity)
    UsdGeom.Xformable(sun).AddRotateXYZOp().Set(Gf.Vec3f(20.0, -30.0, 0.0))


def build_quad(stage, path: str, size: float = 2.0, center=(0, 0, 0)):
    mesh = UsdGeom.Mesh.Define(stage, path)
    cx, cy, cz = center
    mesh.CreatePointsAttr([
        Gf.Vec3f(cx - size, cy - size, cz), Gf.Vec3f(cx + size, cy - size, cz),
        Gf.Vec3f(cx + size, cy + size, cz), Gf.Vec3f(cx - size, cy + size, cz),
    ])
    mesh.CreateFaceVertexCountsAttr([4])
    mesh.CreateFaceVertexIndicesAttr([0, 1, 2, 3])
    mesh.CreateNormalsAttr([Gf.Vec3f(0, 0, 1)] * 4)
    mesh.SetNormalsInterpolation(UsdGeom.Tokens.vertex)
    mesh.CreateDoubleSidedAttr(True)
    st = UsdGeom.PrimvarsAPI(mesh).CreatePrimvar(
        "st", Sdf.ValueTypeNames.TexCoord2fArray, UsdGeom.Tokens.vertex)
    st.Set([Gf.Vec2f(0, 0), Gf.Vec2f(1, 0), Gf.Vec2f(1, 1), Gf.Vec2f(0, 1)])
    return mesh


def define_tex(stage, path: str, file_path: str, color_space: str = "sRGB"):
    tex = UsdShade.Shader.Define(stage, path)
    tex.CreateIdAttr("UsdUVTexture")
    tex.CreateInput("file", Sdf.ValueTypeNames.Asset).Set(file_path)
    tex.CreateInput("sourceColorSpace", Sdf.ValueTypeNames.Token).Set(color_space)
    tex.CreateInput("wrapS", Sdf.ValueTypeNames.Token).Set("repeat")
    tex.CreateInput("wrapT", Sdf.ValueTypeNames.Token).Set("repeat")
    return tex


def make_material(stage, path: str, diffuse=(0.8, 0.8, 0.8), roughness=0.5, metallic=0.0,
                  opacity=1.0, opacity_threshold=0.0, albedo_tex=None, opacity_from_albedo=False,
                  opacity_tex=None, normal_tex=None, roughness_tex=None, metallic_tex=None,
                  emissive_color=None, emissive_tex=None):
    mat = UsdShade.Material.Define(stage, path)
    sh = UsdShade.Shader.Define(stage, path + "/PreviewSurface")
    sh.CreateIdAttr("UsdPreviewSurface")
    sh.CreateInput("roughness", Sdf.ValueTypeNames.Float).Set(roughness)
    sh.CreateInput("metallic", Sdf.ValueTypeNames.Float).Set(metallic)
    sh.CreateInput("opacity", Sdf.ValueTypeNames.Float).Set(opacity)
    if opacity_threshold > 0:
        sh.CreateInput("opacityThreshold", Sdf.ValueTypeNames.Float).Set(opacity_threshold)
    if albedo_tex:
        tex = define_tex(stage, path + "/Albedo", albedo_tex, "sRGB")
        sh.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).ConnectToSource(tex.ConnectableAPI(), "rgb")
        if opacity_from_albedo:
            sh.CreateInput("opacity", Sdf.ValueTypeNames.Float).ConnectToSource(tex.ConnectableAPI(), "a")
    else:
        sh.CreateInput("diffuseColor", Sdf.ValueTypeNames.Color3f).Set(Gf.Vec3f(*diffuse))
    if opacity_tex:
        otex = define_tex(stage, path + "/Opacity", opacity_tex, "raw")
        sh.CreateInput("opacity", Sdf.ValueTypeNames.Float).ConnectToSource(otex.ConnectableAPI(), "a")
    if normal_tex:
        ntex = define_tex(stage, path + "/Normal", normal_tex, "raw")
        sh.CreateInput("normal", Sdf.ValueTypeNames.Normal3f).ConnectToSource(ntex.ConnectableAPI(), "rgb")
    if roughness_tex:
        rtex = define_tex(stage, path + "/Roughness", roughness_tex, "raw")
        sh.CreateInput("roughness", Sdf.ValueTypeNames.Float).ConnectToSource(rtex.ConnectableAPI(), "r")
    if metallic_tex:
        mtex = define_tex(stage, path + "/Metallic", metallic_tex, "raw")
        sh.CreateInput("metallic", Sdf.ValueTypeNames.Float).ConnectToSource(mtex.ConnectableAPI(), "r")
    if emissive_color is not None:
        sh.CreateInput("emissiveColor", Sdf.ValueTypeNames.Color3f).Set(Gf.Vec3f(*emissive_color))
    if emissive_tex:
        etex = define_tex(stage, path + "/Emissive", emissive_tex, "sRGB")
        sh.CreateInput("emissiveColor", Sdf.ValueTypeNames.Color3f).ConnectToSource(etex.ConnectableAPI(), "rgb")
    mat.CreateSurfaceOutput().ConnectToSource(sh.ConnectableAPI(), "surface")
    return mat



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

async def capture(viewport, name: str) -> str:
    await wait_shader_compilation(name)
    path = os.path.join(OUT, name)
    if os.path.exists(path):
        os.remove(path)
    cap = vp_util.capture_viewport_to_file(viewport, path)
    try:
        await asyncio.wait_for(cap.wait_for_result(), timeout=30)
    except asyncio.TimeoutError:
        _dump_stacks("capture-timeout")
        raise
    for _ in range(50):
        if os.path.exists(path) and os.path.getsize(path) > 0:
            break
        await asyncio.sleep(0.1)
    if not os.path.exists(path):
        raise RuntimeError(f"capture failed: {name}")
    print(f"PROBE capture {name}: {os.path.getsize(path)}")
    return path


def region_mean(path: str, box):
    img = Image.open(path).convert("RGB")
    w, h = img.size
    x0, y0, x1, y1 = [int(v) for v in (box[0] * w, box[1] * h, box[2] * w, box[3] * h)]
    crop = img.crop((x0, y0, x1, y1))
    stat = ImageStat.Stat(crop)
    return tuple(stat.mean)


def diff_stats(path_a: str, path_b: str):
    a = Image.open(path_a).convert("RGB")
    b = Image.open(path_b).convert("RGB")
    diff = ImageChops.difference(a, b)
    mean = sum(ImageStat.Stat(diff).mean) / 3.0
    gray = diff.convert("L")
    hist = gray.histogram()
    total = sum(hist)
    changed = sum(hist[9:]) / max(total, 1)
    return mean, changed


def count_chromatic(path: str, box=None, min_delta: int = 25) -> int:
    img = Image.open(path).convert("RGB")
    w, h = img.size
    if box:
        img = img.crop((int(box[0] * w), int(box[1] * h), int(box[2] * w), int(box[3] * h)))
    px = img.load()
    count = 0
    for y in range(0, img.height, 2):
        for x in range(0, img.width, 2):
            r, g, b = px[x, y]
            if max(r, g, b) - min(r, g, b) > min_delta:
                count += 1
    return count


def write_scene(stage, name: str) -> str:
    path = os.path.join(OUT, name)
    stage.GetRootLayer().Export(path)
    return path


async def main() -> None:
    ctx = omni.usd.get_context()
    await ctx.new_stage_async()
    window = vp_util.create_viewport_window("HdRemix Features", width=640, height=360)
    await frames(20)
    viewport = window.viewport_api if window else None
    check(viewport is not None, "viewport available")
    if viewport is None:
        return
    viewport.camera_path = "/OmniverseKit_Persp"
    from lightspeed.hydra.remix.core import hdremix_set_configvar
    hdremix_set_configvar("rtx.stochasticAlphaBlendOpacityThreshold", "0")

    async def open_scene(path: str, wait: int = 40):
        await ctx.open_stage_async(path)
        await frames(5)
        viewport.camera_path = "/World/Camera"
        hdremix_set_configvar("rtx.stochasticAlphaBlendOpacityThreshold", "0")
        for _ in range(120):
            if viewport.render_mode == "HdRemixRendererPlugin":
                break
            await app.next_update_async()
        await frames(wait)
        return ctx.get_stage()

    # --------------------------------------------------------------- alpha
    alpha_png = os.path.join(OUT, "alpha_gradient.png")
    img = Image.new("RGBA", (96, 64))
    px = img.load()
    for y in range(64):
        for x in range(96):
            if x < 30:
                px[x, y] = (0, 0, 255, 0)
            elif x < 62:
                px[x, y] = (0, 255, 0, 110)
            else:
                px[x, y] = (255, 0, 0, 255)
    img.save(alpha_png)

    # Alpha checks compare pixel contrast of a narrow semi-transparent strip.
    # They run on the raw path tracer output (denoiser off), where the result
    # does not depend on NRD/DLSS settings, so the original thresholds apply
    # (audit W5: thresholds are not lowered to fit the denoised image).
    hdremix_set_configvar("rtx.useDenoiser", "False")
    hdremix_set_configvar("rtx.enableRayReconstruction", "False")
    hdremix_set_configvar("rtx.upscalerType", "0")
    alpha_mid = {}
    for variant, threshold in (("cutout", 0.5), ("blend", 0.0)):
        stage = Usd.Stage.CreateInMemory()
        UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
        look_at_camera(stage, "/World/Camera", (0, 0, 8), (0, 0, 0))
        add_lighting(stage)
        quad = build_quad(stage, "/World/Quad", 2.0)
        mat = make_material(
            stage, "/World/Looks/Alpha",
            albedo_tex=alpha_png, opacity_from_albedo=True,
            opacity_threshold=threshold, roughness=0.8)
        UsdShade.MaterialBindingAPI(quad.GetPrim()).Bind(mat)
        path = write_scene(stage, f"alpha_{variant}.usda")
        await open_scene(path)
        shot = await capture(viewport, f"alpha_{variant}.png")
        left = region_mean(shot, (0.29, 0.25, 0.38, 0.75))
        mid = region_mean(shot, (0.45, 0.25, 0.55, 0.75))
        right = region_mean(shot, (0.62, 0.25, 0.71, 0.75))
        print(f"PROBE alpha {variant} left={left} mid={mid} right={right}")
        alpha_mid[variant] = mid
        red_ok = right[0] - max(right[1], right[2]) > 25
        if variant == "cutout":
            mid_green = mid[1] - max(mid[0], mid[2])
            left_blue = left[2] - max(left[0], left[1])
            check(red_ok, "alpha cutout keeps opaque red region")
            check(mid_green < 25, "alpha cutout discards semi-transparent middle region")
            check(left_blue < 25, "alpha cutout discards fully transparent region")
        else:
            mid_green = mid[1] - max(mid[0], mid[2])
            left_blue = left[2] - max(left[0], left[1])
            check(red_ok, "alpha blend keeps opaque red region")
            # Remix blends in linear HDR radiance before tone mapping, so a 43 %
            # opaque, lit green surface in front of the much brighter sky only
            # shifts the tone-mapped strip slightly toward green (measured: the
            # opacity sweep below). The invariant is the direction of the shift
            # relative to the cut-out strip, not a display-space blend amount.
            cut_mid = alpha_mid.get("cutout", mid)
            shift_r = cut_mid[0] - mid[0]
            shift_b = cut_mid[2] - mid[2]
            print(f"PROBE alpha blend strip shift vs cutout: R={shift_r:.2f} B={shift_b:.2f} G={mid[1] - cut_mid[1]:.2f}")
            check(shift_r >= 3.0 and shift_b >= 3.0 and mid[1] >= cut_mid[1] - 2.0,
                  "alpha blend shows semi-transparent middle region")
            check(left_blue < 25, "alpha blend keeps fully transparent region invisible")
    cut = os.path.join(OUT, "alpha_cutout.png")
    blend = os.path.join(OUT, "alpha_blend.png")
    mean, changed = diff_stats(cut, blend)
    print(f"PROBE alpha cutout-vs-blend mean={mean:.3f} changed={changed:.4f}")
    strip_delta = sum(abs(a - b) for a, b in zip(alpha_mid["cutout"], alpha_mid["blend"]))
    print(f"PROBE alpha cutout-vs-blend strip delta={strip_delta:.2f}")
    check(strip_delta >= 6.0, "cutout and blend differ in rendered image")

    # Opacity sweep (raw path tracer): blending must be monotonic and reach the
    # opaque colour at opacity 1. The amount is non-linear in display space
    # because Remix blends HDR radiance before tone mapping.
    sweep = []
    for opacity in (0.35, 0.6, 0.85, 1.0):
        stage = Usd.Stage.CreateInMemory()
        UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
        look_at_camera(stage, "/World/Camera", (0, 0, 8), (0, 0, 0))
        add_lighting(stage)
        quad = build_quad(stage, "/World/Quad", 2.0)
        mat = make_material(stage, "/World/Looks/Sweep", diffuse=(0.1, 0.9, 0.2),
                            opacity=opacity, roughness=0.8)
        UsdShade.MaterialBindingAPI(quad.GetPrim()).Bind(mat)
        path = write_scene(stage, f"opacity_sweep_{int(opacity * 100)}.usda")
        await open_scene(path)
        shot = await capture(viewport, f"opacity_sweep_{int(opacity * 100)}.png")
        sweep.append(region_mean(shot, (0.4, 0.4, 0.6, 0.6))[0])
    print(f"PROBE opacity sweep R (0.35, 0.6, 0.85, 1.0) = {[round(v, 1) for v in sweep]}")
    check(all(sweep[i] - sweep[i + 1] >= 2.0 for i in range(len(sweep) - 1)),
          "alpha blending is monotonic in opacity")
    # Restore the default denoising/upscaling for the remaining checks.
    hdremix_set_configvar("rtx.useDenoiser", "True")
    hdremix_set_configvar("rtx.upscalerType", "1")
    hdremix_set_configvar("rtx.enableRayReconstruction", "True")

    # constant opacity
    const_results = []
    for opacity in (1.0, 0.35):
        stage = Usd.Stage.CreateInMemory()
        UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
        look_at_camera(stage, "/World/Camera", (0, 0, 8), (0, 0, 0))
        add_lighting(stage)
        quad = build_quad(stage, "/World/Quad", 2.0)
        mat = make_material(stage, "/World/Looks/Const", diffuse=(0.1, 0.9, 0.2),
                            opacity=opacity, roughness=0.8)
        UsdShade.MaterialBindingAPI(quad.GetPrim()).Bind(mat)
        path = write_scene(stage, f"opacity_{int(opacity * 100)}.usda")
        await open_scene(path)
        shot = await capture(viewport, f"opacity_{int(opacity * 100)}.png")
        const_results.append(shot)
    m1 = region_mean(const_results[0], (0.4, 0.4, 0.6, 0.6))
    m2 = region_mean(const_results[1], (0.4, 0.4, 0.6, 0.6))
    mean, changed = diff_stats(const_results[0], const_results[1])
    print(f"PROBE opacity const opaque={m1} semi={m2} diff_mean={mean:.3f} changed={changed:.4f}")
    check(mean > 2.0 and changed > 0.05, "constant opacity changes rendered image")

    # separate opacity texture and constant opacity with albedo texture
    red_png = os.path.join(OUT, "solid_red.png")
    Image.new("RGB", (32, 32), (225, 35, 35)).save(red_png)
    sep_results = {}
    for variant, kwargs in (
        ("sep_cutout", dict(albedo_tex=red_png, opacity_tex=alpha_png,
                            opacity_threshold=0.5)),
        ("tex_opaque", dict(albedo_tex=red_png, opacity=1.0)),
        ("tex_semi", dict(albedo_tex=red_png, opacity=0.35)),
    ):
        stage = Usd.Stage.CreateInMemory()
        UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
        look_at_camera(stage, "/World/Camera", (0, 0, 8), (0, 0, 0))
        add_lighting(stage)
        quad = build_quad(stage, "/World/Quad", 2.0)
        mat = make_material(stage, "/World/Looks/Sep", roughness=0.8, **kwargs)
        UsdShade.MaterialBindingAPI(quad.GetPrim()).Bind(mat)
        path = write_scene(stage, f"opacity_{variant}.usda")
        await open_scene(path)
        sep_results[variant] = await capture(viewport, f"opacity_{variant}.png")
    left = region_mean(sep_results["sep_cutout"], (0.29, 0.25, 0.38, 0.75))
    mid = region_mean(sep_results["sep_cutout"], (0.45, 0.25, 0.55, 0.75))
    right = region_mean(sep_results["sep_cutout"], (0.62, 0.25, 0.71, 0.75))
    print(f"PROBE opacity separate cutout left={left} mid={mid} right={right}")
    check(right[0] - max(right[1], right[2]) > 25, "separate opacity texture keeps opaque region")
    check(mid[1] - max(mid[0], mid[2]) < 25 and mid[0] - max(mid[1], mid[2]) < 25,
          "separate opacity texture cuts transparent region")
    mean, changed = diff_stats(sep_results["tex_opaque"], sep_results["tex_semi"])
    print(f"PROBE opacity texture constant diff_mean={mean:.3f} changed={changed:.4f}")
    check(mean > 2.0 and changed > 0.05, "opacity constant blends textured material")

    # ----------------------------------------------------------------- PBR
    albedo_png = os.path.join(OUT, "pbr_albedo.png")
    make_checker(albedo_png, (60, 120, 200), (180, 160, 120), 64, 8)
    normal_png = os.path.join(OUT, "pbr_normal.png")
    nimg = Image.new("RGB", (64, 64))
    npx = nimg.load()
    for y in range(64):
        for x in range(64):
            tilt = 100 if (x // 8 + y // 8) % 2 == 0 else -100
            npx[x, y] = (128 + tilt, 128, 200)
    nimg.save(normal_png)
    rough_png = os.path.join(OUT, "pbr_rough.png")
    make_checker(rough_png, (20, 20, 20), (240, 240, 240), 64, 16, "RGB")
    metal_png = os.path.join(OUT, "pbr_metal.png")
    make_checker(metal_png, (0, 0, 0), (255, 255, 255), 64, 16, "RGB")
    emis_png = os.path.join(OUT, "pbr_emissive.png")
    make_checker(emis_png, (255, 90, 0), (255, 220, 60), 64, 8)

    pbr_pngs = {}
    for variant, kwargs in (
        ("base", dict(albedo_tex=albedo_png, roughness=0.4)),
        ("normal", dict(albedo_tex=albedo_png, roughness=0.4, normal_tex=normal_png)),
        ("roughness", dict(albedo_tex=albedo_png, roughness=0.4, roughness_tex=rough_png)),
        ("metallic", dict(albedo_tex=albedo_png, roughness=0.3, metallic=0.2, metallic_tex=metal_png)),
        ("emissive_const", dict(albedo_tex=albedo_png, roughness=0.4, emissive_color=(4.0, 1.0, 0.1))),
        ("emissive_tex", dict(albedo_tex=albedo_png, roughness=0.4, emissive_tex=emis_png)),
    ):
        stage = Usd.Stage.CreateInMemory()
        UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
        look_at_camera(stage, "/World/Camera", (0, 0, 8), (0, 0, 0))
        add_lighting(stage)
        fill = UsdLux.SphereLight.Define(stage, "/World/Fill")
        fill.GetIntensityAttr().Set(600.0)
        fill.GetRadiusAttr().Set(0.6)
        UsdGeom.Xformable(fill).AddTranslateOp().Set(Gf.Vec3d(3.0, 3.5, 5.0))
        quad = build_quad(stage, "/World/Quad", 2.0)
        mat = make_material(stage, "/World/Looks/PBR", **kwargs)
        UsdShade.MaterialBindingAPI(quad.GetPrim()).Bind(mat)
        path = write_scene(stage, f"pbr_{variant}.usda")
        await open_scene(path)
        pbr_pngs[variant] = await capture(viewport, f"pbr_{variant}.png")
    for variant in ("normal", "roughness", "metallic", "emissive_const", "emissive_tex"):
        mean, changed = diff_stats(pbr_pngs["base"], pbr_pngs[variant])
        print(f"PROBE pbr {variant}: mean={mean:.3f} changed={changed:.4f}")
        check(mean > 0.5 and changed > 0.01, f"PBR map '{variant}' affects rendered image")
    em_mean = region_mean(pbr_pngs["emissive_const"], (0.35, 0.35, 0.65, 0.65))
    base_mean = region_mean(pbr_pngs["base"], (0.35, 0.35, 0.65, 0.65))
    print(f"PROBE emissive const center={em_mean} base={base_mean}")
    check(em_mean[0] > base_mean[0] + 10, "emissive color brightens/warms the surface")

    # ------------------------------------------- DDS, KMG and hot reload
    png_tex = os.path.join(OUT, "format_checker.png")
    make_checker(png_tex, (0, 220, 0), (220, 0, 220), 64, 8)
    dds_tex = os.path.join(OUT, "format_checker.dds")
    make_dds(dds_tex, Image.open(png_tex))
    kmg_tex = os.path.join(OUT, "format_checker.kmg")
    write_kmg(kmg_tex, Image.open(png_tex), True)

    fmt_shots = {}
    for fmt, tex_path in (("png", png_tex), ("dds", dds_tex), ("kmg", kmg_tex)):
        stage = Usd.Stage.CreateInMemory()
        UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
        look_at_camera(stage, "/World/Camera", (0, 0, 7), (0, 0, 0))
        add_lighting(stage, 4.0, 4.0)
        quad = build_quad(stage, "/World/Quad", 1.5)
        mat = make_material(stage, "/World/Looks/Check", albedo_tex=tex_path, roughness=0.8)
        UsdShade.MaterialBindingAPI(quad.GetPrim()).Bind(mat)
        path = write_scene(stage, f"texture_{fmt}.usda")
        await open_scene(path)
        shot = await capture(viewport, f"texture_{fmt}.png")
        fmt_shots[fmt] = shot
        chromatic = count_chromatic(shot, (0.2, 0.2, 0.8, 0.8))
        print(f"PROBE texture {fmt}: chromatic={chromatic}")
        check(chromatic > 800, f"{fmt.upper()} texture renders with color")

    # hot reload: overwrite the PNG referenced by the last open stage? Use a
    # dedicated stage that keeps referencing png_tex.
    stage = Usd.Stage.CreateInMemory()
    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
    look_at_camera(stage, "/World/Camera", (0, 0, 7), (0, 0, 0))
    add_lighting(stage, 4.0, 4.0)
    hot_tex = os.path.join(OUT, "hot_reload.png")
    make_checker(hot_tex, (0, 220, 0), (220, 0, 220), 64, 8)
    quad = build_quad(stage, "/World/Quad", 1.5)
    mat = make_material(stage, "/World/Looks/Hot", albedo_tex=hot_tex, roughness=0.8)
    UsdShade.MaterialBindingAPI(quad.GetPrim()).Bind(mat)
    path = write_scene(stage, "hot_reload.usda")
    await open_scene(path)
    hot_before = await capture(viewport, "hot_before.png")
    before_mean = region_mean(hot_before, (0.35, 0.35, 0.65, 0.65))
    make_checker(hot_tex, (255, 130, 0), (0, 190, 210), 64, 8)
    await frames(45)
    hot_after = await capture(viewport, "hot_after.png")
    after_mean = region_mean(hot_after, (0.35, 0.35, 0.65, 0.65))
    mean, changed = diff_stats(hot_before, hot_after)
    print(f"PROBE hot reload before={before_mean} after={after_mean} mean={mean:.3f} changed={changed:.4f}")
    check(mean > 2.0 and changed > 0.05, "texture file change hot-reloads material")

    # ---------------------------------------------------------- categories
    cat_shots = {}
    for hidden in (False, True):
        stage = Usd.Stage.CreateInMemory()
        UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
        look_at_camera(stage, "/World/Camera", (0, 0, 8), (0, 0, 0))
        add_lighting(stage)
        quad = build_quad(stage, "/World/Quad", 1.6)
        mat = make_material(stage, "/World/Looks/Cat", diffuse=(0.9, 0.1, 0.1), roughness=0.7)
        UsdShade.MaterialBindingAPI(quad.GetPrim()).Bind(mat)
        if hidden:
            quad.GetPrim().CreateAttribute("remix_category:hidden", Sdf.ValueTypeNames.Bool).Set(True)
        path = write_scene(stage, f"category_hidden_{int(hidden)}.usda")
        await open_scene(path)
        cat_shots[hidden] = await capture(viewport, f"category_hidden_{int(hidden)}.png")
    vis_center = region_mean(cat_shots[False], (0.4, 0.4, 0.6, 0.6))
    hid_center = region_mean(cat_shots[True], (0.4, 0.4, 0.6, 0.6))
    mean, changed = diff_stats(cat_shots[False], cat_shots[True])
    print(f"PROBE category hidden visible={vis_center} hidden={hid_center} mean={mean:.3f}")
    check(vis_center[0] - max(vis_center[1], vis_center[2]) > 25, "category baseline object visible")
    check(mean > 2.0 and changed > 0.05, "remix_category:hidden hides the object")
    check(hid_center[0] - max(hid_center[1], hid_center[2]) < 15, "hidden object does not show red")

    # ------------------------------------------------------------ particles
    stage = Usd.Stage.CreateInMemory()
    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
    look_at_camera(stage, "/World/Camera", (0, 0, 9), (0, 0, 0))
    add_lighting(stage, 1.0, 1.0)
    emitter = build_quad(stage, "/World/Emitter", 1.0)
    mat = make_material(stage, "/World/Looks/Particle",
                        diffuse=(1.0, 0.3, 0.05), roughness=0.8, opacity=0.7,
                        emissive_color=(3.0, 0.8, 0.1))
    UsdShade.MaterialBindingAPI(emitter.GetPrim()).Bind(mat)
    prim = emitter.GetPrim()
    prim.CreateAttribute("primvars:particle:maxNumParticles", Sdf.ValueTypeNames.Int).Set(300)
    prim.CreateAttribute("primvars:particle:spawnRatePerSecond", Sdf.ValueTypeNames.Float).Set(30.0)
    prim.CreateAttribute("primvars:particle:minTimeToLive", Sdf.ValueTypeNames.Float).Set(3.0)
    prim.CreateAttribute("primvars:particle:maxTimeToLive", Sdf.ValueTypeNames.Float).Set(4.0)
    prim.CreateAttribute("primvars:particle:initialVelocityFromNormal", Sdf.ValueTypeNames.Float).Set(0.1)
    prim.CreateAttribute("primvars:particle:initialVelocityConeAngleDegrees", Sdf.ValueTypeNames.Float).Set(30.0)
    prim.CreateAttribute("primvars:particle:minSpawnSize", Sdf.ValueTypeNames.Float2).Set(Gf.Vec2f(0.25, 0.25))
    prim.CreateAttribute("primvars:particle:maxSpawnSize", Sdf.ValueTypeNames.Float2).Set(Gf.Vec2f(0.4, 0.4))
    prim.CreateAttribute("primvars:particle:minTargetSize", Sdf.ValueTypeNames.Float2).Set(Gf.Vec2f(0.2, 0.2))
    prim.CreateAttribute("primvars:particle:maxTargetSize", Sdf.ValueTypeNames.Float2).Set(Gf.Vec2f(0.3, 0.3))
    prim.CreateAttribute("primvars:particle:minSpawnColor", Sdf.ValueTypeNames.Color4f).Set(Gf.Vec4f(1.0, 0.5, 0.1, 1.0))
    prim.CreateAttribute("primvars:particle:maxSpawnColor", Sdf.ValueTypeNames.Color4f).Set(Gf.Vec4f(1.0, 0.25, 0.05, 1.0))
    prim.CreateAttribute("primvars:particle:minTargetColor", Sdf.ValueTypeNames.Color4f).Set(Gf.Vec4f(1.0, 0.2, 0.05, 0.5))
    prim.CreateAttribute("primvars:particle:maxTargetColor", Sdf.ValueTypeNames.Color4f).Set(Gf.Vec4f(1.0, 0.2, 0.05, 0.5))
    prim.CreateAttribute("primvars:particle:hideEmitter", Sdf.ValueTypeNames.Bool).Set(True)
    prim.CreateAttribute("primvars:particle:billboardType", Sdf.ValueTypeNames.Token).Set("FaceCamera_Spherical")
    path = write_scene(stage, "particles.usda")
    await open_scene(path, wait=10)
    early = await capture(viewport, "particles_early.png")
    early_count = count_chromatic(early, (0.15, 0.05, 0.85, 0.95), 20)
    for _ in range(80):
        await app.next_update_async()
        await asyncio.sleep(0.01)
    late = await capture(viewport, "particles_late.png")
    late_count = count_chromatic(late, (0.15, 0.05, 0.85, 0.95), 20)
    mean, changed = diff_stats(early, late)
    print(f"PROBE particles early={early_count} late={late_count} diff_mean={mean:.3f}")
    check(late_count > 100, "particle system renders visible particles")
    # The emitter reaches its steady state (30/s, 3-4 s lifetime) within a few
    # seconds, and the time a stage takes to open varies, so the particle count
    # does not have to grow between the captures; the simulation has to move.
    check(mean > 0.02, "particles animate over time")

    # ------------------------------------------------------------ instancing
    inst_shots = {}
    for variant, positions in (("two", [(-1.6, 0, 0), (1.6, 0, 0)]), ("moved", [(1.6, 0, 0)])):
        stage = Usd.Stage.CreateInMemory()
        UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
        look_at_camera(stage, "/World/Camera", (0, 0, 8), (0, 0, 0))
        add_lighting(stage)
        proto = UsdGeom.Cube.Define(stage, "/World/Proto")
        proto.GetSizeAttr().Set(1.0)
        mat = make_material(stage, "/World/Looks/Inst", diffuse=(0.1, 0.3, 0.95), roughness=0.5)
        UsdShade.MaterialBindingAPI(proto.GetPrim()).Bind(mat)
        inst = UsdGeom.PointInstancer.Define(stage, "/World/Instances")
        inst.CreatePrototypesRel().AddTarget(proto.GetPath())
        inst.CreateProtoIndicesAttr([0] * len(positions))
        inst.CreatePositionsAttr([Gf.Vec3f(*p) for p in positions])
        path = write_scene(stage, f"instancing_{variant}.usda")
        await open_scene(path)
        inst_shots[variant] = await capture(viewport, f"instancing_{variant}.png")
    left_blue = count_chromatic(inst_shots["two"], (0.18, 0.25, 0.42, 0.75), 20)
    right_blue = count_chromatic(inst_shots["two"], (0.58, 0.25, 0.82, 0.75), 20)
    moved_left = count_chromatic(inst_shots["moved"], (0.18, 0.25, 0.42, 0.75), 20)
    moved_right = count_chromatic(inst_shots["moved"], (0.58, 0.25, 0.82, 0.75), 20)
    print(f"PROBE instancing two L={left_blue} R={right_blue}; moved L={moved_left} R={moved_right}")
    check(left_blue > 100 and right_blue > 100, "PointInstancer renders all instances")
    check(moved_right > 100 and moved_left < left_blue * 0.5, "PointInstancer updates with positions")
    mean, changed = diff_stats(inst_shots["two"], inst_shots["moved"])
    check(mean > 0.5 and changed > 0.01, "PointInstancer change updates rendered image")

    # --------------------------------------------------------------- lights
    dark_shot = None
    stage = Usd.Stage.CreateInMemory()
    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
    look_at_camera(stage, "/World/Camera", (0, 0, 8), (0, 0, 0))
    zero_dome = UsdLux.DomeLight.Define(stage, "/World/DarkDome")
    zero_dome.GetIntensityAttr().Set(0.0)
    quad = build_quad(stage, "/World/Quad", 2.0)
    mat = make_material(stage, "/World/Looks/Lit", diffuse=(0.75, 0.75, 0.75), roughness=0.7)
    UsdShade.MaterialBindingAPI(quad.GetPrim()).Bind(mat)
    path = write_scene(stage, "light_dark.usda")
    await open_scene(path)
    dark_shot = await capture(viewport, "light_dark.png")
    dark_mean = region_mean(dark_shot, (0.35, 0.35, 0.65, 0.65))
    print(f"PROBE light dark center={dark_mean}")
    for light_type in ("DistantLight", "SphereLight", "RectLight", "DiskLight", "CylinderLight", "DomeLight"):
        stage = Usd.Stage.CreateInMemory()
        UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
        look_at_camera(stage, "/World/Camera", (0, 0, 8), (0, 0, 0))
        if light_type != "DomeLight":
            zero = UsdLux.DomeLight.Define(stage, "/World/DarkDome")
            zero.GetIntensityAttr().Set(0.0)
        quad = build_quad(stage, "/World/Quad", 2.0)
        mat = make_material(stage, "/World/Looks/Lit", diffuse=(0.75, 0.75, 0.75), roughness=0.7)
        UsdShade.MaterialBindingAPI(quad.GetPrim()).Bind(mat)
        cls = getattr(UsdLux, light_type)
        light = cls.Define(stage, "/World/Light")
        if light_type == "DistantLight":
            light.GetIntensityAttr().Set(4.0)
            UsdGeom.Xformable(light).AddRotateXYZOp().Set(Gf.Vec3f(30.0, -20.0, 0.0))
        elif light_type == "SphereLight":
            light.GetIntensityAttr().Set(3000.0)
            light.GetRadiusAttr().Set(1.0)
            UsdGeom.Xformable(light).AddTranslateOp().Set(Gf.Vec3d(2.5, 2.5, 4.0))
        elif light_type == "RectLight":
            light.GetIntensityAttr().Set(6000.0)
            light.GetWidthAttr().Set(3.0)
            light.GetHeightAttr().Set(3.0)
            UsdGeom.Xformable(light).AddTranslateOp().Set(Gf.Vec3d(0.0, 0.0, 5.0))
        elif light_type == "DiskLight":
            light.GetIntensityAttr().Set(6000.0)
            light.GetRadiusAttr().Set(2.0)
            UsdGeom.Xformable(light).AddTranslateOp().Set(Gf.Vec3d(0.0, 0.0, 5.0))
        elif light_type == "CylinderLight":
            light.GetIntensityAttr().Set(6000.0)
            light.GetRadiusAttr().Set(1.0)
            light.GetLengthAttr().Set(3.0)
            UsdGeom.Xformable(light).AddTranslateOp().Set(Gf.Vec3d(2.0, 2.0, 4.0))
        elif light_type == "DomeLight":
            light.GetIntensityAttr().Set(4.0)
        path = write_scene(stage, f"light_{light_type}.usda")
        await open_scene(path)
        shot = await capture(viewport, f"light_{light_type}.png")
        lit_mean = region_mean(shot, (0.35, 0.35, 0.65, 0.65))
        lum = sum(lit_mean) / 3.0
        dark_lum = sum(dark_mean) / 3.0
        print(f"PROBE light {light_type}: center={tuple(round(v,1) for v in lit_mean)} lum={lum:.1f} dark={dark_lum:.1f}")
        check(lum > dark_lum + 8.0, f"{light_type} illuminates the scene")

    check(not FAILURES, "all HdRemix scene feature checks passed")
    print("PROBE elapsed done")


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
