"""Stage 9: effect of the Linux main-loop frame-rate limit, measured inside the Toolkit (--exec).

Environment:
  MLL_LIMIT     limit to apply: 30, 60, 120 or 0 (unlimited)
  MLL_PROJECT   project to open (a real captured project), shown in an HdRemix viewport
  MLL_SECONDS   length of the steady measurement (default 120)
The original value of the persistent preference is restored before the Toolkit quits, so the run
does not change the user's configuration.

Prints MLL lines:
  MLL rate       updates per second, frame interval p50/p95/max (ms)
  MLL ui         button click (omni.kit.ui_test, real event path) to callback, p50/p95 (ms)
  MLL edit       USD edit through omni.kit.commands to the next update, p50/p95 (ms)
  MLL manip      transform drag (TransformPrimSRT every update for 3 s): updates applied per second
  MLL viewport   viewport frames delivered per second (HdRemix render results)
  MLL done
"""

import asyncio
import os
import statistics
import time
import traceback

import carb
import carb.settings
import omni.kit.app
import omni.kit.commands
import omni.kit.undo
import omni.kit.viewport.utility as vp_util
import omni.ui as ui
import omni.usd
from pxr import Gf, UsdGeom

APP = omni.kit.app.get_app()
S = carb.settings.get_settings()
PREF = "/persistent/exts/lightspeed.hdremix.renderer_settings/mainLoopRateLimitLinux"
LIMIT = int(os.environ.get("MLL_LIMIT", "60"))
PROJECT = os.environ.get("MLL_PROJECT", "")
SECONDS = float(os.environ.get("MLL_SECONDS", "120"))


def pct(values, q):
    values = sorted(values)
    return values[min(len(values) - 1, int(q * (len(values) - 1) + 0.5))] if values else float("nan")


async def frames(n):
    for _ in range(n):
        await APP.next_update_async()


async def measure_rate(seconds):
    stamps = []
    t0 = time.perf_counter()
    while time.perf_counter() - t0 < seconds:
        await APP.next_update_async()
        stamps.append(time.perf_counter())
    iv = [(b - a) * 1000 for a, b in zip(stamps, stamps[1:])]
    print(f"MLL rate limit={LIMIT} updates_per_s={len(stamps) / (stamps[-1] - t0):.1f} "
          f"interval_ms p50={pct(iv, .5):.1f} p95={pct(iv, .95):.1f} max={max(iv):.1f}", flush=True)


async def measure_ui():
    manager = APP.get_extension_manager()
    if not manager.is_extension_enabled("omni.kit.ui_test"):
        manager.set_extension_enabled_immediate("omni.kit.ui_test", True)
        await frames(5)
    from omni.kit import ui_test
    hits = []
    window = ui.Window("MLL probe", width=240, height=120)
    with window.frame:
        with ui.VStack():
            ui.Button("Probe", identifier="mll_probe", clicked_fn=lambda: hits.append(time.perf_counter()))
    await frames(10)
    button = ui_test.find("MLL probe//Frame/**/Button[*].identifier=='mll_probe'")
    lat = []
    for _ in range(20):
        n = len(hits)
        t0 = time.perf_counter()
        await button.click()
        while len(hits) == n and time.perf_counter() - t0 < 5:
            await APP.next_update_async()
        if len(hits) > n:
            lat.append((hits[-1] - t0) * 1000)
    window.visible = False
    window.destroy()
    print(f"MLL ui clicks={len(lat)}/20 latency_ms p50={pct(lat, .5):.1f} p95={pct(lat, .95):.1f}", flush=True)


def first_xformable(stage):
    for prim in stage.Traverse():
        if prim.IsA(UsdGeom.Xformable) and "/meshes/" in str(prim.GetPath()):
            return prim
    for prim in stage.Traverse():
        if prim.IsA(UsdGeom.Xformable):
            return prim
    return None


async def measure_edit_and_manip(stage, context_name):
    prim = first_xformable(stage)
    if prim is None:
        print("MLL edit skipped (no xformable prim)", flush=True)
        return
    path = str(prim.GetPath())
    lat = []
    for i in range(30):
        t0 = time.perf_counter()
        omni.kit.commands.execute("TransformPrimSRT", path=path, new_translation=Gf.Vec3d(0, 0.01 * i, 0),
                                  usd_context_name=context_name)
        await APP.next_update_async()
        lat.append((time.perf_counter() - t0) * 1000)
    print(f"MLL edit commands=30 to_next_update_ms p50={pct(lat, .5):.1f} p95={pct(lat, .95):.1f}", flush=True)
    n = 0
    t0 = time.perf_counter()
    while time.perf_counter() - t0 < 3.0:
        omni.kit.commands.execute("TransformPrimSRT", path=path, new_translation=Gf.Vec3d(0.01 * n, 0, 0),
                                  usd_context_name=context_name)
        await APP.next_update_async()
        n += 1
    print(f"MLL manip drag_updates_per_s={n / (time.perf_counter() - t0):.1f}", flush=True)
    for _ in range(30 + n):
        omni.kit.undo.undo()
    await frames(5)


async def measure_viewport(viewport, seconds=10.0):
    count = [0]

    def on_frame(*_args, **_kwargs):
        count[0] += 1

    sub = viewport.subscribe_to_frame_change(on_frame) if hasattr(viewport, "subscribe_to_frame_change") else None
    t0 = time.perf_counter()
    start_id = getattr(viewport, "frame_info", {}).get("frame_number") if hasattr(viewport, "frame_info") else None
    await asyncio.sleep(seconds)
    end_id = getattr(viewport, "frame_info", {}).get("frame_number") if hasattr(viewport, "frame_info") else None
    dt = time.perf_counter() - t0
    if sub is not None:
        sub = None
    frames_seen = count[0] if count[0] else ((end_id - start_id) if (start_id is not None and end_id is not None) else -1)
    print(f"MLL viewport frames_per_s={frames_seen / dt:.1f}", flush=True)


async def main():
    original = S.get(PREF)
    try:
        S.set(PREF, LIMIT)  # applied at once by lightspeed.hdremix.renderer_settings (Linux)
        await frames(30)
        print(f"MLL applied pref={S.get(PREF)} kit_enabled={S.get('/app/runLoops/main/rateLimitEnabled')} "
              f"kit_freq={S.get('/app/runLoops/main/rateLimitFrequency')}", flush=True)
        context_name = ""
        viewport = None
        if PROJECT:
            from lightspeed.trex.contexts.setup import Contexts
            context_name = Contexts.STAGE_CRAFT.value
            ctx = omni.usd.get_context(context_name)
            await ctx.open_stage_async(PROJECT)
            await frames(60)
            window = vp_util.create_viewport_window("MLL", usd_context_name=context_name, width=1280, height=720)
            viewport = window.viewport_api
            viewport.resolution = (1280, 720)
            if viewport.render_mode != "HdRemixRendererPlugin":
                viewport.set_hd_engine("pxr", "HdRemixRendererPlugin")
            await frames(600)  # first frames compile pipelines
        print("MLL steady begin", flush=True)
        await measure_rate(SECONDS)
        print("MLL steady end", flush=True)
        await measure_ui()
        if PROJECT:
            await measure_edit_and_manip(omni.usd.get_context(context_name).get_stage(), context_name)
            await measure_viewport(viewport)
        print("MLL done", flush=True)
    except Exception:  # noqa: BLE001
        traceback.print_exc()
        print("MLL error", flush=True)
    finally:
        if original is None:
            S.destroy_item(PREF)
        else:
            S.set(PREF, original)
        await frames(5)
        APP.post_uncancellable_quit(0)


asyncio.ensure_future(main())
