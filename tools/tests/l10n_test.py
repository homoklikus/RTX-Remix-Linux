"""Test integracyjny lokalizacji: glify, pola edytowalne, ścieżki z polskimi znakami,
zapis/odczyt projektu oraz import i eksport zasobów.

Uruchamiane przez `--exec` w aplikacji:
    RTX_REMIX_LANGUAGE=pl tools/run-toolkit.sh --headless --exec "…/l10n_test.py"
"""

import asyncio
import os
import pathlib

import omni.kit.app
import omni.ui as ui
import omni.usd
from pxr import Gf, Usd, UsdGeom

from lightspeed.l10n import catalog, fonts
from lightspeed.l10n import ui_hook

POLISH_LOWER = "ąćęłńóśźż"
POLISH_UPPER = "ĄĆĘŁŃÓŚŹŻ"
FULL_TEXT = "Zażółć gęślą jaźń — ąćęłńóśźż ĄĆĘŁŃÓŚŹŻ"


async def _frames(count: int) -> None:
    app = omni.kit.app.get_app()
    for _ in range(count):
        await app.next_update_async()


def _displayed(widget, prop: str) -> str:
    """Zwraca tekst faktycznie przekazany do widgetu (bez warstwy źródłowej)."""
    base = ui_hook._ORIGINAL_CLASSES.get(type(widget).__name__, type(widget))
    descriptor = getattr(base, prop, None)
    return descriptor.fget(widget) if descriptor is not None and descriptor.fget else ""


def check_glyphs() -> list[str]:
    """Sprawdza, że wszystkie polskie znaki przechodzą przez mapowanie glifów."""
    problems = []
    mapping = fonts.get_font_mapping("pl")
    for char in POLISH_LOWER + POLISH_UPPER:
        if ord(char) <= 0xFF:
            # Znaki Latin-1 (ó, Ó) są w atlasie bez mapowania.
            continue
        mapped = mapping.to_display(char)
        if mapped == char:
            problems.append(f"brak mapowania dla {char!r}")
        elif mapping.from_display(mapped) != char:
            problems.append(f"błędne mapowanie zwrotne dla {char!r}")
    return problems


def check_widgets() -> list[str]:
    """Sprawdza tłumaczenie etykiet, podpowiedzi i brak tłumaczenia pól edytowalnych."""
    problems = []
    label = ui.Label("Save As...")
    displayed = _displayed(label, "text")
    if "Zapisz" not in displayed:
        problems.append(f"etykieta nieprzetłumaczona: {displayed!r}")
    if label.text != "Save As...":
        problems.append(f"getter nie zwraca źródła: {label.text!r}")

    button = ui.Button("Otwórz", tooltip="Asset Import/Ingestion")
    if button.tooltip != "Asset Import/Ingestion":
        problems.append(f"podpowiedź nadpisana: {button.tooltip!r}")
    tooltip_displayed = _displayed(button, "tooltip")
    if "Import" not in tooltip_displayed:
        problems.append(f"podpowiedź nieprzetłumaczona: {tooltip_displayed!r}")

    field = ui.StringField()
    field.model.set_value(FULL_TEXT)
    if field.model.get_value_as_string() != FULL_TEXT:
        problems.append("pole edytowalne zmieniło dane użytkownika")

    label.text = FULL_TEXT
    if label.text != FULL_TEXT:
        problems.append("getter etykiety uszkodził polskie znaki")
    return problems


async def check_paths_and_project(test_dir: pathlib.Path) -> list[str]:
    """Tworzy projekt i zasób o polskiej nazwie ze spacjami, zapisuje i otwiera ponownie."""
    problems = []
    polish_dir = test_dir / "Zażółć gęślą jaźń" / "projekt próbny"
    polish_dir.mkdir(parents=True, exist_ok=True)

    context = omni.usd.get_context()
    await context.new_stage_async()
    stage = context.get_stage()
    cube = UsdGeom.Cube.Define(stage, "/World/Kostka")
    cube.GetSizeAttr().Set(50.0)
    UsdGeom.Xformable(cube).AddTranslateOp().Set(Gf.Vec3d(0, 0, 25))

    project_path = polish_dir / "przechwycenie żółć.usda"
    stage.GetRootLayer().Export(str(project_path))
    if not project_path.is_file() or project_path.stat().st_size == 0:
        problems.append(f"nie zapisano projektu: {project_path}")
    else:
        reopened = Usd.Stage.Open(str(project_path))
        if not reopened or not reopened.GetPrimAtPath("/World/Kostka"):
            problems.append("ponowne otwarcie projektu nie zachowało zawartości")

    export_path = polish_dir / "eksport próbny.usda"
    stage.Export(str(export_path))
    if not export_path.is_file():
        problems.append("eksport sceny nie powiódł się")

    text_path = polish_dir / "notatka z ogonkami.txt"
    text_path.write_text(FULL_TEXT, encoding="utf-8")
    if text_path.read_text(encoding="utf-8") != FULL_TEXT:
        problems.append("odczyt pliku z polskimi znakami zwrócił inne dane")
    return problems


async def main() -> None:
    """Uruchamia wszystkie sprawdzenia i wypisuje wynik."""
    test_dir = pathlib.Path(os.environ["RTX_TEST_DIR"])
    test_dir.mkdir(parents=True, exist_ok=True)
    await _frames(10)

    problems = []
    problems += check_glyphs()
    problems += check_widgets()
    problems += await check_paths_and_project(test_dir)

    print("PROBE language:", catalog.get_active_language())
    print("PROBE glyph_map:", len(fonts.get_font_mapping("pl")._to_display))
    if problems:
        for problem in problems:
            print("PROBE FAIL:", problem)
    else:
        print("PROBE PASS: wszystkie sprawdzenia lokalizacji zakończone powodzeniem")
    omni.kit.app.get_app().post_quit(0)


async def safe_main() -> None:
    """Uruchamia test i konczy aplikacje takze po wyjatku (bez czekania na timeout)."""
    try:
        await main()
    except Exception as exc:  # noqa: BLE001 - kazdy blad ma zakonczyc test
        import traceback

        traceback.print_exc()
        print("PROBE FAIL: wyjatek testu:", repr(exc))
        omni.kit.app.get_app().post_quit(1)


asyncio.ensure_future(safe_main())
