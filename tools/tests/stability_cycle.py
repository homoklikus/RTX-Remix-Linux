"""One Toolkit session of the driver/runtime stability loop (run_stability_loop.sh).

Run through `--exec` in the Kit application with the `remix` backend. In one
session it:
  1. opens the Remix project RTX_PROJECT_PATH in the StageCraft context and
     renders with HdRemix (shader compilation threads are busy right after);
  2. switches the viewport delegate to Storm and back to HdRemix (the Remix
     runtime is destroyed and created again while it may still compile);
  3. closes the stage and opens the project again;
  4. depending on RTX_STABILITY_VARIANT, quits right after opening (the runtime
     shuts down while it loads assets and compiles pipelines) or after rendering.
It prints process counters (open descriptors, RSS, threads) after each step so
the loop can detect leaks. Exit code 0 only if every step completed.
"""

import asyncio
import os
import time

import carb.settings
import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd

APP = omni.kit.app.get_app()
PROJECT = os.environ["RTX_PROJECT_PATH"]
VARIANT = int(os.environ.get("RTX_STABILITY_VARIANT", "0"))
REMIX = "HdRemixRendererPlugin"
STORM = "HdStormRendererPlugin"
FAILED: list[str] = []
CONTEXT_NAME = ""


def counters(step: str) -> None:
    """Prints descriptors, resident memory and threads of this process."""
    fds = len(os.listdir("/proc/self/fd"))
    rss_kb = threads = 0
    with open("/proc/self/status", encoding="utf-8") as status:
        for line in status:
            if line.startswith("VmRSS:"):
                rss_kb = int(line.split()[1])
            elif line.startswith("Threads:"):
                threads = int(line.split()[1])
    print(f"STABILITY counters step={step} fds={fds} rss_kb={rss_kb} threads={threads} t={time.monotonic():.1f}", flush=True)


def check(ok: bool, what: str) -> None:
    print(f"PROBE {'PASS' if ok else 'FAIL'}: {what}", flush=True)
    if not ok:
        FAILED.append(what)


async def frames(count: int) -> None:
    for _ in range(count):
        await APP.next_update_async()


async def viewport_api(context_name: str):
    for _ in range(240):
        viewport = vp_util.get_active_viewport()
        if viewport is not None:
            return viewport
        await APP.next_update_async()
    window = vp_util.create_viewport_window("Stability", usd_context_name=context_name, width=960, height=540)
    await frames(20)
    return window.viewport_api if window else None


async def open_project(usd_context) -> bool:
    result = await usd_context.open_stage_async(PROJECT)
    ok = bool(result[0]) if isinstance(result, tuple) else bool(result)
    stage = usd_context.get_stage()
    return ok and stage is not None


async def main() -> None:
    from lightspeed.trex.contexts.setup import Contexts

    global CONTEXT_NAME
    context_name = Contexts.STAGE_CRAFT.value
    CONTEXT_NAME = context_name
    usd_context = omni.usd.get_context(context_name)
    await frames(20)
    counters("start")

    check(await open_project(usd_context), "project opened")
    viewport = await viewport_api(context_name)
    check(viewport is not None, "viewport available")
    if viewport is None:
        quit_app(1)
        return
    if viewport.render_mode != REMIX:
        viewport.set_hd_engine("pxr", REMIX)
    if VARIANT == 1:
        # Quit while the runtime is still loading and compiling.
        await frames(5)
        counters("early-quit")
        quit_app(0 if not FAILED else 1)
        return
    await frames(90)
    check(viewport.render_mode == REMIX, "HdRemix renders the project")
    counters("rendered")

    viewport.set_hd_engine("pxr", STORM)
    await frames(30)
    viewport.set_hd_engine("pxr", REMIX)
    await frames(VARIANT == 2 and 3 or 60)
    check(viewport.render_mode == REMIX, "delegate switched Storm -> HdRemix")
    counters("switched")

    await usd_context.new_stage_async()
    await frames(20)
    check(await open_project(usd_context), "project reopened")
    await frames(60)
    counters("reopened")

    quit_app(0 if not FAILED else 1)


def quit_app(code):
    """Quit without the Toolkit's unsaved-changes prompt.

    The Toolkit registers shutdown interrupters (lightspeed.event.shutdown_base)
    that cancel a plain post_quit when the stage has unsaved edits and open a
    dialog; nobody answers it in an unattended run.  Report whether the stage
    was dirty, then use the uncancellable quit so the shutdown path still runs.
    """
    try:
        stage = omni.usd.get_context(CONTEXT_NAME).get_stage()
        dirty = [l.identifier for l in stage.GetUsedLayers() if l.dirty] if stage else []
        print(f"STABILITY dirty_layers={len(dirty)} {dirty[:3]}", flush=True)
    except Exception as exc:  # noqa: BLE001 - diagnostic only
        print(f"STABILITY dirty_layers=? ({exc})", flush=True)
    if hasattr(APP, "post_uncancellable_quit"):
        APP.post_uncancellable_quit(code)
    else:
        APP.post_quit(code)


asyncio.ensure_future(main())
