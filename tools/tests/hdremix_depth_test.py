"""Depth AOV test for the native HdRemix delegate (backend `remix`).

Checks with a real render that the delegate publishes a depth AOV which Kit
uses to composite the grid, selection outlines and manipulators:
  * the render pass receives a `depth` AOV binding,
  * the depth image matches the projected depth of known geometry
    (D3D/GL window depth in [0, 1], 1 where nothing was hit),
  * a nearer object gives smaller depth than the wall behind it,
  * depth follows the camera (moves when the camera moves).
Requires `RTX_VP_OUT`.
"""

import asyncio
import os
import struct

import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd
from pxr import Gf, Sdf, UsdGeom, UsdLux

OUT = os.environ.get("RTX_VP_OUT", "/tmp")
os.makedirs(OUT, exist_ok=True)
app = omni.kit.app.get_app()
FAILURES: list[str] = []
NEAR, FAR = 1.0, 100.0


def check(condition: bool, message: str) -> None:
    print(f"PROBE {'PASS' if condition else 'FAIL'}: {message}")
    if not condition:
        FAILURES.append(message)


async def frames(count: int) -> None:
    for _ in range(count):
        await app.next_update_async()


def window_depth(distance: float) -> float:
    """Window depth [0, 1] of a point `distance` in front of the camera."""
    return (FAR / (FAR - NEAR)) * (1.0 - NEAR / distance)


def build_scene(stage, eye_z: float) -> None:
    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.y)
    UsdGeom.SetStageMetersPerUnit(stage, 1.0)
    world = UsdGeom.Xform.Define(stage, "/World")
    stage.SetDefaultPrim(world.GetPrim())
    cam = UsdGeom.Camera.Define(stage, "/World/Camera")
    cam.GetClippingRangeAttr().Set(Gf.Vec2f(NEAR, FAR))
    cam.GetFocalLengthAttr().Set(18.0)
    cam.AddTranslateOp().Set(Gf.Vec3d(0.0, 0.0, eye_z))
    # Wall at z = -2 covering the left half of the view, cube in front of it.
    wall = UsdGeom.Mesh.Define(stage, "/World/Wall")
    wall.GetPointsAttr().Set([(-30, -30, -2), (0, -30, -2), (0, 30, -2), (-30, 30, -2)])
    wall.GetFaceVertexCountsAttr().Set([4])
    wall.GetFaceVertexIndicesAttr().Set([0, 1, 2, 3])
    wall.GetDisplayColorAttr().Set([(0.6, 0.6, 0.6)])
    cube = UsdGeom.Cube.Define(stage, "/World/Cube")
    cube.GetSizeAttr().Set(2.0)  # front face at z = +1
    cube.AddTranslateOp().Set(Gf.Vec3d(-1.5, 0.0, 0.0))
    cube.GetDisplayColorAttr().Set([(0.8, 0.2, 0.2)])
    UsdLux.DomeLight.Define(stage, "/World/Dome").GetIntensityAttr().Set(1.0)
    sun = UsdLux.DistantLight.Define(stage, "/World/Sun")
    sun.GetIntensityAttr().Set(3.0)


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
        await app.next_update_async()
        waited += 1
    if seen_active:
        print(f"PROBE shader compilation before {name}: waited {waited} frames ({waited - zero} compiling)")
    if waited >= timeout_frames:
        check(False, f"shaders compiled within {timeout_frames} frames before {name}")


async def capture_aovs(viewport, names):
    """Returns ({aov name: (width, height, format, bytes)}, all aov names)."""
    # Stage 7: Remix skips path tracing while it compiles shaders, so the depth AOV is not written
    # yet (the full regression of 19 Dec read depth 1.0 everywhere after the fixed 120 frames).
    await wait_shader_compilation("depth AOV capture")
    from omni.kit.widget.viewport.capture import RenderCapture

    seen: list[str] = []
    results: dict = {}
    pending: list = []

    class Probe(RenderCapture):
        def capture(self, aov_map, frame_info, hydra_texture, result_handle):  # noqa: D401
            seen.extend(sorted(aov_map.keys()))
            super().capture(aov_map, frame_info, hydra_texture, result_handle)

        def capture_aov(self, name, aov):  # noqa: PLW0237
            def _done(buffer, buffer_size, width, height, fmt, _name=name):
                try:
                    import ctypes

                    ctypes.pythonapi.PyCapsule_GetPointer.restype = ctypes.c_void_p
                    ctypes.pythonapi.PyCapsule_GetPointer.argtypes = [ctypes.py_object, ctypes.c_char_p]
                    ptr = ctypes.pythonapi.PyCapsule_GetPointer(buffer, None)
                    data = ctypes.string_at(ptr, buffer_size)
                except Exception:  # pylint: disable=broad-except
                    data = bytes(buffer) if not isinstance(buffer, (bytes, bytearray)) else buffer
                results[_name] = (width, height, str(fmt), data)

            pending.append(name)
            self.deliver_aov_buffer(_done, aov)

    probe = Probe(names, names)
    viewport.schedule_capture(probe)
    await asyncio.wait_for(probe.wait_for_result(), timeout=30)
    for _ in range(100):
        if all(n in results for n in pending):
            break
        await asyncio.sleep(0.05)
    return results, seen


DEPTH_FORMAT = {"fmt": ""}


def sample(width, height, data, fx, fy):
    """Window depth at the given fraction of the image (y from the top).

    Kit resolves the delegate's float depth AOV into its own depth buffer,
    which is D24_UNORM_S8_UINT (depth in the low 24 bits) or a float format.
    """
    x = min(width - 1, int(fx * width))
    y = min(height - 1, int(fy * height))
    bpp = len(data) // (width * height)
    offset = (y * width + x) * bpp
    raw = struct.unpack_from("<I", data, offset)[0]
    if "D24" in DEPTH_FORMAT["fmt"]:
        value = (raw & 0xFFFFFF) / float(0xFFFFFF)
    else:
        value = struct.unpack_from("<f", data, offset)[0]
    # Kit's viewport depth buffer is reverse-Z (near = 1, far = 0); it converts
    # the delegate's conventional [0, 1] depth AOV when compositing.
    return 1.0 - value


def histogram(width, height, data):
    bpp = len(data) // (width * height)
    values = {}
    for i in range(0, width * height, 97):
        raw = struct.unpack_from("<I", data, i * bpp)[0]
        values[raw] = values.get(raw, 0) + 1
    return sorted(values.items(), key=lambda kv: -kv[1])[:6]


async def main() -> None:
    ctx = omni.usd.get_context()
    await ctx.new_stage_async()
    window = vp_util.create_viewport_window("HdRemix Depth", width=640, height=480)
    await frames(20)
    viewport = window.viewport_api if window else None
    check(viewport is not None, "viewport available")
    if viewport is None:
        return
    viewport.resolution = (640, 480)

    async def open_scene(eye_z: float) -> None:
        path = os.path.join(OUT, f"depth_scene_{int(eye_z)}.usda")
        from pxr import Usd

        stage = Usd.Stage.CreateNew(path)
        build_scene(stage, eye_z)
        stage.GetRootLayer().Save()
        await ctx.open_stage_async(path)
        await frames(5)
        viewport.camera_path = "/World/Camera"
        for _ in range(120):
            if viewport.render_mode == "HdRemixRendererPlugin":
                break
            await app.next_update_async()
        await frames(60)

    await open_scene(8.0)
    results, seen = await capture_aovs(viewport, ["Depth", "depth", "DepthLinearized", "HdrColor", "LdrColor"])
    print(f"PROBE aov names: {seen}")
    depth_key = next((k for k in ("Depth", "depth") if k in results), None)
    check(depth_key is not None, "viewport exposes a depth AOV from HdRemix")
    if depth_key is None:
        return
    w, h, fmt, data = results[depth_key]
    print(f"PROBE depth aov {depth_key}: {w}x{h} fmt={fmt} bytes={len(data)}")
    DEPTH_FORMAT["fmt"] = fmt
    print(f"PROBE depth raw histogram: {[(hex(k), v) for k, v in histogram(w, h, data)]}")
    check(len(data) >= w * h * 4, "depth AOV holds one float per pixel")

    # Camera at z=8: cube front face (z=+1) at distance 7, wall (z=-2) at 10,
    # nothing on the right half (sky, depth 1).
    cube_d = sample(w, h, data, 0.37, 0.5)
    wall_d = sample(w, h, data, 0.10, 0.15)
    sky_d = sample(w, h, data, 0.85, 0.5)
    exp_cube, exp_wall = window_depth(7.0), window_depth(10.0)
    print(f"PROBE depth cube={cube_d:.5f} (exp {exp_cube:.5f}) wall={wall_d:.5f} (exp {exp_wall:.5f}) sky={sky_d:.5f}")
    check(abs(cube_d - exp_cube) < 2e-3, "cube depth matches projected depth")
    check(abs(wall_d - exp_wall) < 2e-3, "wall depth matches projected depth")
    check(cube_d < wall_d, "nearer surface has smaller depth")
    check(sky_d > 0.9999, "no hit gives far depth (1.0)")

    await open_scene(12.0)
    results2, _ = await capture_aovs(viewport, [depth_key])
    if depth_key in results2:
        w2, h2, _, data2 = results2[depth_key]
        cube_far = sample(w2, h2, data2, 0.42, 0.5)
        print(f"PROBE depth after camera move cube={cube_far:.5f} (exp {window_depth(11.0):.5f})")
        check(abs(cube_far - window_depth(11.0)) < 2e-3, "depth follows the camera")
    else:
        check(False, "depth AOV captured after camera move")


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
