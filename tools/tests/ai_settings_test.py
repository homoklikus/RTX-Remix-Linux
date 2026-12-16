"""Test integracyjny ustawień AI/upscalingu w Toolkicie.

Sprawdza deskryptory ustawień, mapowanie na opcje dxvk-remix, wykrywanie GPU,
statusy funkcji natywnych, tłumaczenia PL, panel omni.ui oraz mostek
persistent settings -> hdremix_set_configvar.

Uruchamiane przez `--exec`:
    RTX_REMIX_LANGUAGE=pl tools/run-toolkit.sh --headless --no-window \
        --exec "<projekt>/tools/tests/ai_settings_test.py"
"""

import asyncio
import json
import os
import pathlib
import shutil
import tomllib
from unittest.mock import patch

import carb.settings
import omni.kit.app
import omni.ui as ui

from lightspeed.hdremix.renderer_settings import ai_settings
from lightspeed.hdremix.renderer_settings import settings_bridge
from lightspeed.hdremix.renderer_settings.ai_settings import (
    AI_SETTINGS,
    AI_SETTINGS_TITLE,
    AiSettingKind,
    ai_setting_runtime_values,
    coerce_ai_value,
    detect_gpu,
    format_ai_value,
    get_feature_statuses,
)
from lightspeed.hdremix.renderer_settings.ai_settings_panel import AiSettingsPanel

PREFIX = "/persistent/exts/lightspeed.hdremix.renderer_settings"


async def _frames(count: int) -> None:
    app = omni.kit.app.get_app()
    for _ in range(count):
        await app.next_update_async()


def _check_descriptors(problems: list[str]) -> None:
    root = pathlib.Path(os.environ.get("RTX_REMIX_ROOT", "."))
    config_path = (
        root
        / "sources/toolkit-remix/source/extensions/lightspeed.hdremix.renderer_settings/config/extension.toml"
    )
    with config_path.open("rb") as handle:
        config = tomllib.load(handle)["settings"]["persistent"]["exts"]["lightspeed.hdremix.renderer_settings"]

    seen = set()
    for setting in AI_SETTINGS:
        if setting.identifier in seen:
            problems.append(f"duplicate AI setting identifier: {setting.identifier}")
        seen.add(setting.identifier)
        if setting.setting_path != f"{PREFIX}/{setting.identifier}":
            problems.append(f"bad setting path for {setting.identifier}: {setting.setting_path}")
        if setting.identifier not in config:
            problems.append(f"missing extension.toml default for {setting.identifier}")
        elif config[setting.identifier] != setting.default:
            problems.append(
                f"default mismatch for {setting.identifier}: library={setting.default!r} toml={config[setting.identifier]!r}"
            )
        if setting.kind == AiSettingKind.ENUM and setting.default != 0:
            if not (0 <= int(setting.default) < len(setting.options)):
                problems.append(f"default enum index out of range for {setting.identifier}")


def _check_runtime_mapping(problems: list[str]) -> None:
    by_id = {setting.identifier: setting for setting in AI_SETTINGS}

    cases = (
        ("denoiserMode", 0, {"rtx.useDenoiser": "True", "rtx.useDenoiserReferenceMode": "False"}),
        ("denoiserMode", 1, {"rtx.useDenoiser": "True", "rtx.useDenoiserReferenceMode": "True"}),
        ("denoiserMode", 2, {"rtx.useDenoiser": "False", "rtx.useDenoiserReferenceMode": "False"}),
        ("upscalerMode", 0, {
            "rtx.dlssPreset": "2",
            "rtx.upscalerType": "1",
            "rtx.enableRayReconstruction": "True",
        }),
        ("upscalerMode", 1, {"rtx.upscalerType": "1", "rtx.enableRayReconstruction": "False"}),
        ("upscalerMode", 2, {"rtx.upscalerType": "3", "rtx.enableRayReconstruction": "False"}),
        ("upscalerMode", 3, {"rtx.upscalerType": "2", "rtx.enableRayReconstruction": "False"}),
        ("upscalerMode", 4, {"rtx.upscalerType": "0", "rtx.enableRayReconstruction": "False"}),
        ("qualityDLSS", 0, {"rtx.qualityDLSS": "4"}),
        ("qualityDLSS", 1, {"rtx.qualityDLSS": "3"}),
        ("qualityDLSS", 5, {"rtx.qualityDLSS": "5"}),
        ("dlssPresetSR", 1, {"rtx.dlss.preset": "10"}),
        ("dlssPresetSR", 4, {"rtx.dlss.preset": "13"}),
        ("dlssPresetRR", 1, {"rtx.rayreconstruction.preset": "4"}),
        ("dlssPresetRR", 3, {"rtx.rayreconstruction.preset": "6"}),
        ("frameGeneration", True, {"rtx.dlfg.enable": "True"}),
        ("frameGeneration", False, {"rtx.dlfg.enable": "False"}),
        ("maxInterpolatedFrames", 0, {"rtx.dlfg.maxInterpolatedFrames": "1"}),
        ("maxInterpolatedFrames", 2, {"rtx.dlfg.maxInterpolatedFrames": "3"}),
        ("reflexMode", 2, {"rtx.reflexMode": "2"}),
        ("imageTransferMode", 0, {"rtx.hdremix.imageTransfer": "auto"}),
        ("imageTransferMode", 1, {"rtx.hdremix.imageTransfer": "gpu"}),
        ("imageTransferMode", 2, {"rtx.hdremix.imageTransfer": "cpu"}),
    )
    for identifier, raw, expected in cases:
        mapping = dict(ai_setting_runtime_values(by_id[identifier], raw))
        for key, value in expected.items():
            if mapping.get(key) != value:
                problems.append(f"{identifier}={raw!r}: {key}={mapping.get(key)!r}, expected {value!r}")

    if format_ai_value(True) != "True" or format_ai_value(False) != "False":
        problems.append("format_ai_value must produce dxvk-remix Boolean tokens")
    if coerce_ai_value(by_id["qualityDLSS"], 99) != by_id["qualityDLSS"].default:
        problems.append("out-of-range enum must fall back to default")


def _check_gpu_and_features(problems: list[str]) -> None:
    gpu = detect_gpu()
    if shutil.which("nvidia-smi") and not gpu.available:
        problems.append("nvidia-smi is present but detect_gpu() reported no GPU")
    if gpu.available and not gpu.name:
        problems.append("detect_gpu() returned an empty name")

    statuses = {status.identifier: status for status in get_feature_statuses(gpu)}
    expected_ids = {
        "nrd", "dlss_sr", "dlss_rr", "dlss_fg", "dlss_nr", "reflex",
        "nrc", "rtxio", "aftermath", "xess", "crash_reports", "gpu_sharing", "textures", "wsi",
    }
    missing = expected_ids - set(statuses)
    if missing:
        problems.append(f"missing feature statuses: {sorted(missing)}")
    states = {"Available", "Partial", "Unavailable", "Independent implementation", "Local only"}
    for status in statuses.values():
        if status.state not in states:
            problems.append(f"invalid feature state {status.state!r} for {status.identifier}")
        if not status.detail:
            problems.append(f"feature {status.identifier} has no reason/detail")
    # Stage 5: what the native Linux runtime really provides (see the compatibility report).
    expected_states = {
        "dlss_nr": "Unavailable",
        "nrc": "Independent implementation",
        "xess": "Independent implementation",
        "rtxio": "Independent implementation",
        "reflex": "Partial",
        "aftermath": "Partial",
        "crash_reports": "Local only",
    }
    for identifier, state in expected_states.items():
        if statuses[identifier].state != state:
            problems.append(f"{identifier} should be {state!r} in the native Linux runtime, is {statuses[identifier].state!r}")


def _check_l10n(problems: list[str]) -> None:
    root = pathlib.Path(os.environ.get("RTX_REMIX_ROOT", "."))
    l10n_dir = root / "sources/toolkit-remix/source/extensions/lightspeed.l10n/data/l10n"
    pl = json.loads((l10n_dir / "pl.json").read_text(encoding="utf-8"))["entries"]
    en = json.loads((l10n_dir / "en.json").read_text(encoding="utf-8"))["entries"]
    required = [
        AI_SETTINGS_TITLE,
        "GPU & Feature Availability",
        AI_SETTINGS[0].label,
        AI_SETTINGS[0].tooltip,
        "DLSS Ray Reconstruction",
        "NRD (Real-time)",
        "Unavailable",
        "Independent implementation",
        "Local only",
        "Temporal Upscaler (Linux)",
        "Crash reports",
    ]
    for text in required:
        if text not in en:
            problems.append(f"missing source string in en.json: {text!r}")
        if text not in pl:
            problems.append(f"missing Polish translation for: {text!r}")


async def _check_panel_and_bridge(problems: list[str]) -> None:
    settings = carb.settings.get_settings()
    backups = {setting.setting_path: settings.get(setting.setting_path) for setting in AI_SETTINGS}
    try:
        window = ui.Window("AI Settings Test", width=640, height=900)
        try:
            with window.frame:
                panel = AiSettingsPanel("test_ai", "Setting.Label")
                await _frames(2)
                if len(panel._widgets) != len(AI_SETTINGS):
                    problems.append(
                        f"AI panel built {len(panel._widgets)} widgets for {len(AI_SETTINGS)} settings"
                    )
                upscaler = next(s for s in AI_SETTINGS if s.identifier == "upscalerMode")
                settings.set(upscaler.setting_path, 1)
                await _frames(2)
                if int(settings.get(upscaler.setting_path)) != 1:
                    problems.append("AI panel setting write did not persist")
                if panel._gpu is None or not panel._features:
                    problems.append("AI panel did not expose GPU/feature status data")
                panel.destroy()
        finally:
            window.destroy()

        # Mostek: zmiana ustawienia ma trafić do runtime przez hdremix_set_configvar.
        calls: list[tuple[str, str]] = []
        bridge = settings_bridge.HdRemixSettingsBridge()
        with (
            patch.object(settings_bridge, "_hdremix_set_configvar", side_effect=lambda k, v: calls.append((k, v))),
            patch.object(settings_bridge, "is_remix_extern_ready", return_value=True),
            patch.object(settings_bridge, "get_dlss_neural_rendering_support",
                         return_value=settings_bridge.RemixSupport.SUPPORTED),
        ):
            bridge._is_running = True
            transfer = next(s for s in AI_SETTINGS if s.identifier == "imageTransferMode")
            bridge._on_ai_setting_changed(transfer)
            if ("rtx.hdremix.imageTransfer", "cpu") not in calls:
                settings.set(transfer.setting_path, 2)
                bridge._on_ai_setting_changed(transfer)
            if ("rtx.hdremix.imageTransfer", "cpu") not in calls:
                problems.append(f"bridge did not push imageTransfer=cpu: {calls!r}")
            calls.clear()
            upscaler = next(s for s in AI_SETTINGS if s.identifier == "upscalerMode")
            settings.set(upscaler.setting_path, 1)
            bridge._on_ai_setting_changed(upscaler)
            mapped = dict(calls)
            if mapped.get("rtx.enableRayReconstruction") != "False" or mapped.get("rtx.upscalerType") != "1":
                problems.append(f"bridge did not push DLSS SR mapping: {calls!r}")
            bridge.stop()
            bridge.destroy()
    finally:
        for path, value in backups.items():
            if value is None:
                settings.destroy_item(path)
            else:
                settings.set(path, value)


async def main() -> None:
    test_dir = pathlib.Path(os.environ.get("RTX_TEST_DIR", "/tmp/rtx_ai_settings_test"))
    test_dir.mkdir(parents=True, exist_ok=True)
    await _frames(5)

    problems: list[str] = []
    _check_descriptors(problems)
    _check_runtime_mapping(problems)
    _check_gpu_and_features(problems)
    _check_l10n(problems)
    await _check_panel_and_bridge(problems)

    gpu = detect_gpu()
    print(f"PROBE GPU: available={gpu.available} name={gpu.name!r} driver={gpu.driver!r} "
          f"vram_mib={gpu.memory_mib} detail={gpu.detail!r}")
    for status in get_feature_statuses(gpu):
        print(f"PROBE FEATURE {status.identifier}: {status.state} ({status.detail})")
    if problems:
        for problem in problems:
            print("PROBE FAIL:", problem)
    else:
        print("PROBE PASS: ustawienia AI, GPU, statusy funkcji, PL/EN i mostek runtime dzialaja")
    omni.kit.app.get_app().post_quit(1 if problems else 0)


asyncio.ensure_future(main())
