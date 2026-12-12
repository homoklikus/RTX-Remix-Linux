"""Otwiera projekt w GUI i pozostawia aplikację uruchomioną (do zrzutu ekranu)."""

import asyncio
import os

import omni.kit.app
import omni.usd


async def _wait_frames(count: int) -> None:
    """Czeka podaną liczbę klatek."""
    app = omni.kit.app.get_app()
    for _ in range(count):
        await app.next_update_async()


async def main() -> None:
    """Otwiera projekt i ładuje układ workspace."""
    project_path = os.environ["RTX_PROJECT_PATH"]
    from lightspeed.common import constants
    from lightspeed.trex.contexts.setup import Contexts
    from lightspeed.trex.utils.widget.quicklayout import load_layout
    from omni.flux.utils.widget.resources import get_quicklayout_config

    await _wait_frames(30)
    usd_context = omni.usd.get_context(Contexts.STAGE_CRAFT.value)
    await usd_context.open_stage_async(project_path)
    task = load_layout(get_quicklayout_config(constants.LayoutFiles.WORKSPACE_PAGE))
    if task is not None:
        await task
    print("PROBE project opened in GUI")


asyncio.ensure_future(main())
