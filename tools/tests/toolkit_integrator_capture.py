"""Opens a project in StageCraft, selects the indirect integrator like a user
in the preferences does, and captures the HdRemix viewport.

Run through `--exec`. RTX_PROJECT_PATH: project, RTX_VP_OUT: output dir,
RTX_INTEGRATOR_MODE: 0 importance sampling, 1 ReSTIR GI, 2 Neural Radiance Cache.

The Toolkit applies its integrator at start-up only when overrideCaptureIntegrator
is set, and without forcing rtx.graphicsPreset to Custom, so the automatic preset
can shadow it (settings_bridge.py, same on Windows). A change of the setting
during the session goes through _force_graphics_preset_custom + the push, which
is what a user selecting the integrator in the preferences does; this script
makes that change once HdRemix is running.
"""

import asyncio
import os

import carb.settings
import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd

_BASE = "/persistent/exts/lightspeed.hdremix.renderer_settings"


async def _frames(count: int) -> None:
    app = omni.kit.app.get_app()
    for _ in range(count):
        await app.next_update_async()


async def main() -> None:
    from lightspeed.hydra.remix.core import is_remix_extern_ready
    from lightspeed.trex.contexts.setup import Contexts

    project = os.environ["RTX_PROJECT_PATH"]
    out_dir = os.environ.get("RTX_VP_OUT", "/tmp")
    mode = int(os.environ.get("RTX_INTEGRATOR_MODE", "2"))
    settings = carb.settings.get_settings()

    await _frames(30)
    ctx = omni.usd.get_context(Contexts.STAGE_CRAFT.value)
    await ctx.open_stage_async(project)
    await _frames(60)
    window = vp_util.create_viewport_window(
        "StageCraft Integrator Test", usd_context_name=Contexts.STAGE_CRAFT.value, width=960, height=540
    )
    viewport = window.viewport_api if window else None
    print("PROBE viewport engine:", viewport.hydra_engine if viewport else None,
          "render mode:", viewport.render_mode if viewport else None, flush=True)

    for _ in range(600):
        if is_remix_extern_ready():
            break
        await _frames(1)
    print("PROBE remix extern ready:", is_remix_extern_ready(), flush=True)
    await _frames(30)

    # The user's action: enable the override, then pick the integrator. Setting a
    # different value first makes sure the change event fires even when the
    # persisted value already equals the requested one.
    settings.set(f"{_BASE}/overrideCaptureIntegrator", True)
    settings.set(f"{_BASE}/integrateIndirectMode", (mode + 1) % 3)
    await _frames(5)
    settings.set(f"{_BASE}/integrateIndirectMode", mode)
    print("PROBE integrator selected:", mode, flush=True)
    await _frames(240)   # cache warm-up / accumulation

    if viewport is not None:
        out_path = os.path.join(out_dir, "viewport_project.png")
        capture = vp_util.capture_viewport_to_file(viewport, out_path)
        await capture.wait_for_result()
        await _frames(10)
        print("PROBE captured:", out_path, os.path.getsize(out_path) if os.path.exists(out_path) else 0, flush=True)

    app = omni.kit.app.get_app()
    if hasattr(app, "post_uncancellable_quit"):
        app.post_uncancellable_quit(0)
    else:
        app.post_quit(0)


asyncio.ensure_future(main())
