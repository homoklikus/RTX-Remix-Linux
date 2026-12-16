# Kit --exec script: prints the effective crash reporter and telemetry settings
# of the Toolkit, then quits. Used by tools/tests/run_privacy_check.sh.
import json

import carb.settings
import omni.kit.app

settings = carb.settings.get_settings()
out = {}
for path in ("/crashreporter", "/exts/omni.flux.telemetry.core", "/telemetry", "/privacy", "/structuredLog"):
    value = settings.get(path)
    out[path] = value
print("PRIVACY_SETTINGS " + json.dumps(out, default=str, sort_keys=True))
mgr = omni.kit.app.get_app().get_extension_manager()
for ext in ("omni.flux.telemetry.core", "omni.kit.telemetry", "omni.kit.crashreporter", "carb.crashreporter-breakpad"):
    try:
        print(f"PRIVACY_EXT {ext} enabled={mgr.is_extension_enabled(ext)}")
    except Exception as exc:  # noqa: BLE001
        print(f"PRIVACY_EXT {ext} error={exc}")
omni.kit.app.get_app().post_uncancellable_quit(0)
