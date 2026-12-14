"""Test integracyjny polaczenia Toolkit -> ComfyUI (uruchamiany przez --exec)."""

import asyncio
import os

import carb.settings
import omni.kit.app

from lightspeed.trex.comfyui.core.core import ComfyUICore
from lightspeed.trex.comfyui.core.enums import ComfyUIState


async def main() -> None:
    app = omni.kit.app.get_app()
    for _ in range(20):
        await app.next_update_async()

    port = int(os.environ.get("COMFYUI_PORT", "8190"))
    settings = carb.settings.get_settings()
    settings.set("/persistent/exts/lightspeed.trex.comfyui.core/host", "127.0.0.1")
    settings.set("/persistent/exts/lightspeed.trex.comfyui.core/port", port)
    settings.set("/persistent/exts/lightspeed.trex.comfyui.core/protocol", "http")

    core = ComfyUICore("texturecraft")
    ok = False
    try:
        await core.connect()
        workflows = core.available_workflows
        print("PROBE base_url:", core.base_url)
        print("PROBE state:", getattr(core.state, "value", core.state), "connected:", core.is_connected)
        print("PROBE status:", core.status_message)
        print("PROBE error:", core.last_connection_error)
        print("PROBE workflows:", len(workflows))
        for workflow in workflows:
            print("PROBE wf:", workflow.name)
        ok = (
            core.state == ComfyUIState.RUNNING
            and core.is_connected
            and len(workflows) >= 6
        )
        print("PROBE PASS" if ok else "PROBE FAIL")
    except Exception as exc:  # noqa: BLE001
        print("PROBE FAIL exception:", repr(exc))
    finally:
        core.destroy()
        app.post_quit(0 if ok else 1)


asyncio.ensure_future(main())
