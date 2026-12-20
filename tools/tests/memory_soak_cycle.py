"""Multi-hour Toolkit memory soak (stage 7, section 2). Run through `--exec` in the Kit application
with the remix backend (tools/tests/run_memory_soak.sh).

One Toolkit session with the Remix project RTX_PROJECT_PATH in the StageCraft context and HdRemix:
  phase "work"   (RTX_SOAK_WORK_MIN minutes): the camera orbits, material colours and a transform
                 change every few seconds, the stage stays open (the Vulkan device lives on);
  phase "reopen" (RTX_SOAK_REOPEN_MIN minutes): the stage is closed and the project opened again
                 every RTX_SOAK_REOPEN_PERIOD_S seconds, which ends HdRemix's runtime and creates a
                 new one (a new VkDevice) each time;
  phase "switch" (RTX_SOAK_SWITCH_MIN minutes): the viewport delegate goes Storm -> HdRemix every
                 RTX_SOAK_REOPEN_PERIOD_S seconds (runtime destroyed and created, stage kept).
Every 30 s it prints one SOAK line: elapsed seconds, phase, RSS and peak RSS (kB), glibc heap in
use (mallinfo2), open descriptors, threads, and the counts of reopens/switches so far.
GPU memory is sampled from outside by the run script.
Isolation switches (stage 7 attribution of the growth in the work phase):
  RTX_SOAK_EDITS=0          no USD edits in the work phase (only rendering)
  RTX_SOAK_DELEGATE=storm   the viewport renders with Storm instead of HdRemix
Stage 8 (owners of the growth independent of HdRemix):
  RTX_SOAK_VIEWPORT=0       the viewport does not render in the work phase (updates_enabled = False)
  RTX_SOAK_STAGE=0          no project is opened in the work phase
  RTX_SOAK_EDIT_MODE=commands  edits go through omni.kit.commands (ChangeProperty, undo history)
  RTX_SOAK_TRACEMALLOC=1    Python allocation growth by source line every 10 minutes (TRACEMALLOC lines)
"""

import asyncio
import ctypes
import math
import os
import time

import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd
from pxr import Gf, UsdGeom, UsdShade

APP = omni.kit.app.get_app()
PROJECT = os.environ["RTX_PROJECT_PATH"]
WORK_MIN = float(os.environ.get("RTX_SOAK_WORK_MIN", "60"))
REOPEN_MIN = float(os.environ.get("RTX_SOAK_REOPEN_MIN", "60"))
SWITCH_MIN = float(os.environ.get("RTX_SOAK_SWITCH_MIN", "30"))
PERIOD = float(os.environ.get("RTX_SOAK_REOPEN_PERIOD_S", "120"))
EDITS = os.environ.get("RTX_SOAK_EDITS", "1") != "0"
DELEGATE_NAME = os.environ.get("RTX_SOAK_DELEGATE", "remix")
# Stage 8 isolation switches (section 3):
VIEWPORT_UPDATES = os.environ.get("RTX_SOAK_VIEWPORT", "1") != "0"   # 0: viewport does not render in the work phase
OPEN_STAGE = os.environ.get("RTX_SOAK_STAGE", "1") != "0"            # 0: no project is opened (Kit + UI + empty stage)
EDIT_MODE = os.environ.get("RTX_SOAK_EDIT_MODE", "usd")             # usd: direct USD API; commands: omni.kit.commands (undo history)
TRACEMALLOC = os.environ.get("RTX_SOAK_TRACEMALLOC", "0") == "1"     # Python allocation owners every 10 min
REMIX = "HdRemixRendererPlugin"
STORM = "HdStormRendererPlugin"
START = time.time()
STATE = {"phase": "start", "reopens": 0, "switches": 0, "edits": 0}
MAIN = "HdStormRendererPlugin" if DELEGATE_NAME == "storm" else "HdRemixRendererPlugin"


class _MallInfo2(ctypes.Structure):
    _fields_ = [(n, ctypes.c_size_t) for n in ("arena", "ordblks", "smblks", "hblks", "hblkhd", "usmblks",
                                                "fsmblks", "uordblks", "fordblks", "keepcost")]


_libc = ctypes.CDLL("libc.so.6")
_libc.mallinfo2.restype = _MallInfo2


def report() -> None:
    status = {}
    with open("/proc/self/status", encoding="utf-8") as f:
        for line in f:
            k, _, v = line.partition(":")
            status[k] = v.strip().split()[0] if v.strip() else ""
    mi = _libc.mallinfo2()
    heap_kb = (mi.uordblks + mi.hblkhd) // 1024
    print(f"SOAK t={time.time() - START:.0f} phase={STATE['phase']} rss_kb={status.get('VmRSS')} hwm_kb={status.get('VmHWM')} "
          f"heap_kb={heap_kb} fds={len(os.listdir('/proc/self/fd'))} threads={status.get('Threads')} "
          f"reopens={STATE['reopens']} switches={STATE['switches']} edits={STATE['edits']}", flush=True)


async def frames(count: int) -> None:
    for _ in range(count):
        await APP.next_update_async()


async def tracemalloc_reporter() -> None:
    import tracemalloc
    tracemalloc.start(10)
    base = tracemalloc.take_snapshot()
    while True:
        await asyncio.sleep(600)
        snap = tracemalloc.take_snapshot()
        stats = snap.compare_to(base, "lineno")
        total = sum(st.size_diff for st in stats)
        print(f"TRACEMALLOC t={time.time() - START:.0f} total_diff_kb={total // 1024}", flush=True)
        for st in stats[:15]:
            frame = st.traceback[0]
            print(f"TRACEMALLOC   {st.size_diff // 1024:+} kB {st.count_diff:+} blocks {frame.filename}:{frame.lineno}", flush=True)


async def reporter() -> None:
    while True:
        report()
        await asyncio.sleep(30)


async def viewport_api(context_name: str):
    for _ in range(240):
        viewport = vp_util.get_active_viewport()
        if viewport is not None:
            return viewport
        await APP.next_update_async()
    window = vp_util.create_viewport_window("Soak", usd_context_name=context_name, width=1280, height=720)
    await frames(20)
    return window.viewport_api if window else None


async def open_project(usd_context) -> bool:
    result = await usd_context.open_stage_async(PROJECT)
    ok = bool(result[0]) if isinstance(result, tuple) else bool(result)
    return ok and usd_context.get_stage() is not None


def _set(attr, value) -> None:
    if EDIT_MODE == "commands":
        import omni.kit.commands
        omni.kit.commands.execute("ChangeProperty", prop_path=attr.GetPath(), value=value, prev=attr.Get())
    else:
        attr.Set(value)


def edit_scene(stage, step: int) -> None:
    """Changes one material colour (or roughness) and one transform; restores nothing."""
    shaders = [p for p in stage.Traverse() if p.GetTypeName() == "Shader"][:50]
    if shaders:
        sh = UsdShade.Shader(shaders[step % len(shaders)])
        for name in ("diffuse_color_constant", "diffuseColor"):
            inp = sh.GetInput(name)
            if inp:
                c = 0.5 + 0.4 * math.sin(step * 0.7)
                _set(inp.GetAttr(), Gf.Vec3f(c, 1.0 - c, 0.5))
                break
    xforms = [p for p in stage.Traverse() if p.IsA(UsdGeom.Xformable) and p.GetTypeName() == "Mesh"][:50]
    if xforms:
        x = UsdGeom.Xformable(xforms[step % len(xforms)])
        ops = x.GetOrderedXformOps()
        if ops and ops[0].GetOpType() == UsdGeom.XformOp.TypeTranslate:
            v = ops[0].Get() or Gf.Vec3d(0, 0, 0)
            _set(ops[0].GetAttr(), Gf.Vec3d(v[0] + 0.01 * math.sin(step), v[1], v[2]))
    STATE["edits"] += 1


async def main() -> None:
    from lightspeed.trex.contexts.setup import Contexts

    context_name = Contexts.STAGE_CRAFT.value
    usd_context = omni.usd.get_context(context_name)
    await frames(20)
    asyncio.ensure_future(reporter())
    if OPEN_STAGE and not await open_project(usd_context):
        print("SOAK FAIL project not opened", flush=True)
        APP.post_uncancellable_quit(1)
        return
    if TRACEMALLOC:
        asyncio.ensure_future(tracemalloc_reporter())
    viewport = await viewport_api(context_name)
    if viewport is None:
        print("SOAK FAIL no viewport", flush=True)
        APP.post_uncancellable_quit(1)
        return
    if viewport.render_mode != MAIN:
        viewport.set_hd_engine("pxr", MAIN)
    await frames(120)
    if not VIEWPORT_UPDATES:
        viewport.updates_enabled = False
    print(f"SOAK config edits={int(EDITS)} delegate={viewport.render_mode} viewport={int(VIEWPORT_UPDATES)} "
          f"stage={int(OPEN_STAGE)} edit_mode={EDIT_MODE} tracemalloc={int(TRACEMALLOC)}", flush=True)

    STATE["phase"] = "work"
    end = time.time() + WORK_MIN * 60
    step = 0
    while time.time() < end:
        if EDITS and OPEN_STAGE:
            edit_scene(usd_context.get_stage(), step)
        step += 1
        await frames(60)

    if not VIEWPORT_UPDATES:
        viewport.updates_enabled = True
    STATE["phase"] = "reopen"
    end = time.time() + REOPEN_MIN * 60
    while time.time() < end:
        t0 = time.time()
        await usd_context.new_stage_async()
        await frames(20)
        if not await open_project(usd_context):
            print("SOAK FAIL project reopen", flush=True)
            break
        viewport = await viewport_api(context_name)
        if viewport is not None and viewport.render_mode != REMIX:
            viewport.set_hd_engine("pxr", REMIX)
        STATE["reopens"] += 1
        while time.time() - t0 < PERIOD:
            edit_scene(usd_context.get_stage(), step)
            step += 1
            await frames(60)

    STATE["phase"] = "switch"
    end = time.time() + SWITCH_MIN * 60
    while time.time() < end and viewport is not None:
        t0 = time.time()
        viewport.set_hd_engine("pxr", STORM)
        await frames(30)
        viewport.set_hd_engine("pxr", REMIX)
        STATE["switches"] += 1
        while time.time() - t0 < PERIOD:
            await frames(60)

    STATE["phase"] = "done"
    report()
    print("SOAK DONE", flush=True)
    APP.post_uncancellable_quit(0)


asyncio.ensure_future(main())
