"""Otwiera projekt RTX Remix w kontekście StageCraft i zapisuje zrzut viewportu.

Uruchamiane przez `--exec`. Ścieżka projektu: RTX_PROJECT_PATH; katalog
wynikowy: RTX_VP_OUT.
"""

import asyncio
import os

import carb.settings
import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd


async def _wait_frames(count: int) -> None:
    """Czeka podaną liczbę klatek aplikacji."""
    app = omni.kit.app.get_app()
    for _ in range(count):
        await app.next_update_async()


async def _wait_for_viewport(timeout_frames: int = 240):
    """Czeka na aktywny viewport StageCraft."""
    for _ in range(timeout_frames):
        viewport = vp_util.get_active_viewport()
        if viewport is not None:
            return viewport
        await omni.kit.app.get_app().next_update_async()
    return None


async def main() -> None:
    """Punkt wejścia skryptu."""
    project_path = os.environ["RTX_PROJECT_PATH"]
    out_dir = os.environ.get("RTX_VP_OUT", "/tmp")

    from lightspeed.trex.contexts.setup import Contexts

    await _wait_frames(30)
    usd_context = omni.usd.get_context(Contexts.STAGE_CRAFT.value)
    print("PROBE opening project:", project_path)
    await usd_context.open_stage_async(project_path)
    await _wait_frames(60)

    stage = usd_context.get_stage()
    root_layer = stage.GetRootLayer() if stage else None
    print("PROBE stage:", root_layer.identifier if root_layer else None)
    print("PROBE prim count:", len(stage.GetPrimAtPath("/").GetChildren()) if stage else 0)

    viewport = await _wait_for_viewport(timeout_frames=60)
    if viewport is None:
        window = vp_util.create_viewport_window(
            "StageCraft Test", usd_context_name=Contexts.STAGE_CRAFT.value, width=960, height=540
        )
        print("PROBE created viewport window:", window)
        await _wait_frames(20)
        viewport = window.viewport_api if window else None
    print("PROBE viewport:", viewport)
    if viewport is not None:
        print("PROBE viewport engine:", viewport.hydra_engine, "render mode:", viewport.render_mode)
        await _wait_frames(90)

    settings = carb.settings.get_settings()
    print("PROBE setting rendermode:", settings.get("/pxr/rendermode"))
    print("PROBE setting renderers:", settings.get("/pxr/renderers"))

    if viewport is not None:
        out_path = os.path.join(out_dir, "viewport_project.png")
        capture = vp_util.capture_viewport_to_file(viewport, out_path)
        await capture.wait_for_result()
        print("PROBE captured:", out_path, os.path.getsize(out_path) if os.path.exists(out_path) else 0)

    # An opened project leaves a dirty layer; the Toolkit's unsaved-changes
    # interrupter cancels post_quit, so the uncancellable quit is used (as in
    # stability_cycle.py).
    app = omni.kit.app.get_app()
    if hasattr(app, "post_uncancellable_quit"):
        app.post_uncancellable_quit(0)
    else:
        app.post_quit(0)


asyncio.ensure_future(main())
