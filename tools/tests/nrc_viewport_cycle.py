"""Independent NRC in the real Toolkit viewport (stage 7, section 5). Run through `--exec` with the
remix backend (tools/tests/run_nrc_viewport_check.sh).

In one session with the Remix project RTX_PROJECT_PATH in StageCraft:
  1. select NRC (integrateIndirectMode 2) like the preferences do; render; capture;
  2. change the viewport resolution 960x540 -> 1920x1080 -> 1280x720, capture after each;
  3. switch the integrator NRC -> ReSTIR GI -> NRC (renderer configuration change), capture;
  4. close the stage and open the project again (new HdRemix runtime and NRC context), capture.
Each step prints a PROBE STEP line; the run script matches them with the runtime log (backend
selection and NRC context creation of the independent implementation).
"""

import asyncio
import os

import carb.settings
import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd

_BASE = "/persistent/exts/lightspeed.hdremix.renderer_settings"
APP = omni.kit.app.get_app()


async def frames(count: int) -> None:
    for _ in range(count):
        await APP.next_update_async()


async def capture(viewport, out_dir: str, name: str) -> None:
    path = os.path.join(out_dir, name)
    cap = vp_util.capture_viewport_to_file(viewport, path)
    await cap.wait_for_result()
    # The file is written after the capture result; wait until its size stops changing.
    size, last = 0, -1
    for _ in range(300):
        await frames(1)
        size = os.path.getsize(path) if os.path.exists(path) else 0
        if size > 0 and size == last:
            break
        last = size
    print(f"PROBE captured {name} {size} resolution {tuple(viewport.resolution)}", flush=True)


async def main() -> None:
    from lightspeed.hydra.remix.core import is_remix_extern_ready
    from lightspeed.trex.contexts.setup import Contexts

    project = os.environ["RTX_PROJECT_PATH"]
    out_dir = os.environ.get("RTX_VP_OUT", "/tmp")
    settings = carb.settings.get_settings()
    ctx = omni.usd.get_context(Contexts.STAGE_CRAFT.value)

    await frames(30)
    await ctx.open_stage_async(project)
    await frames(60)
    window = vp_util.create_viewport_window("NRC Viewport Test", usd_context_name=Contexts.STAGE_CRAFT.value,
                                            width=960, height=540)
    viewport = window.viewport_api if window else None
    print("PROBE viewport engine:", viewport.hydra_engine if viewport else None,
          "render mode:", viewport.render_mode if viewport else None, flush=True)
    if viewport is None:
        APP.post_uncancellable_quit(1)
        return
    for _ in range(600):
        if is_remix_extern_ready():
            break
        await frames(1)
    await frames(30)

    print("PROBE STEP 1 select NRC", flush=True)
    # The window size does not set the render resolution (it follows the app default, 1920x1080),
    # and a resolution set right after the window is created is overridden while Remix starts.
    viewport.resolution = (960, 540)
    settings.set(f"{_BASE}/overrideCaptureIntegrator", True)
    settings.set(f"{_BASE}/integrateIndirectMode", 0)
    await frames(5)
    settings.set(f"{_BASE}/integrateIndirectMode", 2)
    await frames(240)
    await capture(viewport, out_dir, "step1_nrc_960x540.png")

    for i, res in enumerate(((1920, 1080), (1280, 720))):
        print(f"PROBE STEP 2.{i + 1} resolution {res[0]}x{res[1]}", flush=True)
        viewport.resolution = res
        await frames(180)
        await capture(viewport, out_dir, f"step2_nrc_{res[0]}x{res[1]}.png")

    print("PROBE STEP 3 integrator NRC -> ReSTIR GI -> NRC", flush=True)
    settings.set(f"{_BASE}/integrateIndirectMode", 1)
    await frames(120)
    await capture(viewport, out_dir, "step3_restir.png")
    settings.set(f"{_BASE}/integrateIndirectMode", 2)
    await frames(180)
    await capture(viewport, out_dir, "step3_nrc_again.png")

    print("PROBE STEP 4 reopen project", flush=True)
    await ctx.new_stage_async()
    await frames(20)
    await ctx.open_stage_async(project)
    await frames(60)
    viewport = vp_util.get_active_viewport() or viewport
    settings.set(f"{_BASE}/integrateIndirectMode", 0)
    await frames(5)
    settings.set(f"{_BASE}/integrateIndirectMode", 2)
    await frames(240)
    await capture(viewport, out_dir, "step4_nrc_reopened.png")
    print("PROBE DONE", flush=True)
    APP.post_uncancellable_quit(0)


asyncio.ensure_future(main())
