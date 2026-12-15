#!/usr/bin/env python3
"""Ekstrakcja tekstów interfejsu z kodu RTX Remix Toolkit.

Skanuje pliki Pythona (argumenty tekstowe widgetów omni.ui, dialogów i menu)
oraz pliki `.kit`/`.toml` (tytuły i opisy aplikacji/rozszerzeń). Wynikiem jest
katalog źródeł (`catalog/en.json`) używany potem do tłumaczeń i raportu pokrycia.

Użycie:
    tools/l10n/extract_strings.py                     # wypisz podsumowanie
    tools/l10n/extract_strings.py --write             # zapisz katalog en.json
    tools/l10n/extract_strings.py --json plik.json    # własna ścieżka wyniku
"""

from __future__ import annotations

import argparse
import ast
import json
import pathlib
import re
import sys

PROJECT_ROOT = pathlib.Path(__file__).resolve().parents[2]
DEFAULT_ROOTS = (
    PROJECT_ROOT / "sources" / "toolkit-remix" / "source" / "extensions",
    PROJECT_ROOT / "sources" / "toolkit-remix" / "source" / "apps",
)
DEFAULT_OUTPUT = (
    PROJECT_ROOT
    / "sources"
    / "toolkit-remix"
    / "source"
    / "extensions"
    / "lightspeed.l10n"
    / "data"
    / "l10n"
    / "en.json"
)
DEFAULT_FRAMEWORK_ROOT = PROJECT_ROOT / ".data" / "work" / "toolkit-build" / "linux-x86_64" / "release" / "extscache"

TEXT_KEYWORDS = {
    "text",
    "label",
    "title",
    "tooltip",
    "name",
    "placeholder_text",
    "message",
    "prompt",
    "header",
    "description_text",
    "button_text",
    "dialog_title",
    "window_title",
}

UI_CALLS = {
    "Label",
    "Button",
    "CheckBox",
    "RadioButton",
    "Tooltip",
    "MenuItem",
    "CollapsableFrame",
    "CollapsableHeader",
    "StringField",
    "IntField",
    "FloatField",
    "ComboBox",
    "MultiComboBox",
    "SimpleSlider",
    "Rectangle",
    "TrexMessageDialog",
    "_build_button",
    "_build_large_button",
}

_SKIP_PATTERNS = (
    re.compile(r"^[a-z0-9_.:/\\-]+$"),  # identyfikatory, klucze, ścieżki
    re.compile(r"^[\W\d_]+$"),  # tylko znaki interpunkcyjne/cyfry
    re.compile(r"^https?://"),
    re.compile(r"^/"),  # ścieżki USD i systemowe
    re.compile(r"^\{[^}]*\}$"),  # czysty placeholder
    re.compile(r"^\$"),  # tokeny Kitu
    re.compile(r"^[A-Z][A-Za-z0-9_]*$"),  # CamelCase identyfikatory
    re.compile(r"^[A-Z0-9_]+$"),  # stałe
)


def _looks_like_ui_text(value: str, allow_single_word: bool = False) -> bool:
    """Sprawdza, czy literał wygląda na tekst widoczny dla użytkownika."""
    text = value.strip()
    if len(text) < 2 or len(text) > 600:
        return False
    if not any(ch.isalpha() for ch in text):
        return False
    if "\n" in text and len(text.split()) < 2:
        return False
    patterns = _SKIP_PATTERNS
    if allow_single_word:
        # Opisy ustawień/statusów w deskryptorach mogą być pojedynczymi słowami
        # ("Available", "Auto", "Off"), które nadal wymagają tłumaczenia.
        patterns = tuple(p for p in _SKIP_PATTERNS if p.pattern not in
                         (r"^[A-Z][A-Za-z0-9_]*$", r"^[A-Z0-9_]+$"))
    for pattern in patterns:
        if pattern.match(text):
            return False
    # Klucze ustawień i nazwy rozszerzeń mają kropki bez spacji.
    if " " not in text and "." in text:
        return False
    return True


def _string_constants(node: ast.AST):
    """Zwraca literały tekstowe z węzła (obsługa konkatenacji i f-stringów)."""
    values = []
    if isinstance(node, ast.Constant) and isinstance(node.value, str):
        values.append(node.value)
    elif isinstance(node, ast.JoinedStr):
        parts = []
        for part in node.values:
            if isinstance(part, ast.Constant) and isinstance(part.value, str):
                parts.append(part.value)
            else:
                parts.append("{}")
        values.append("".join(parts))
    elif isinstance(node, ast.BinOp) and isinstance(node.op, ast.Add):
        left = _string_constants(node.left)
        right = _string_constants(node.right)
        for a in left:
            for b in right:
                values.append(a + b)
    return values


def _string_constants_deep(node: ast.AST):
    """Rozszerzona ekstrakcja literałów dla deskryptorów ustawień (także IfExp/kolekcje)."""
    if isinstance(node, ast.IfExp):
        return _string_constants_deep(node.body) + _string_constants_deep(node.orelse)
    if isinstance(node, (ast.Tuple, ast.List, ast.Set)):
        values = []
        for element in node.elts:
            values.extend(_string_constants_deep(element))
        return values
    return _string_constants(node)


class _Extractor(ast.NodeVisitor):
    def __init__(self, path: pathlib.Path):
        self.path = path
        self.hits: list[tuple[str, int]] = []

    def _add(self, value: str, lineno: int, allow_single_word: bool = False) -> None:
        if _looks_like_ui_text(value, allow_single_word):
            self.hits.append((value, lineno))

    def visit_Call(self, node: ast.Call) -> None:
        func_name = ""
        if isinstance(node.func, ast.Attribute):
            func_name = node.func.attr
        elif isinstance(node.func, ast.Name):
            func_name = node.func.id
        elif isinstance(node.func, ast.Constant):  # pragma: no cover - rzadkie
            func_name = str(node.func.value)

        for keyword in node.keywords:
            if keyword.arg in TEXT_KEYWORDS:
                for value in _string_constants(keyword.value):
                    self._add(value, node.lineno)

        if (func_name in UI_CALLS
                or (func_name == "add_frame" and "/extscache/" not in self.path.as_posix())
                or func_name.endswith("MessageDialog")):
            if node.args:
                for value in _string_constants(node.args[0]):
                    self._add(value, node.lineno)

        # Deskryptory ustawień i statusów funkcji w renderer_settings niosą
        # etykiety, podpowiedzi, opcje i opisy wyświetlane w UI.
        if func_name in ("AiSetting", "DlssSetting", "FeatureStatus"):
            for argument in node.args:
                for value in _string_constants_deep(argument):
                    self._add(value, node.lineno, allow_single_word=True)
            for keyword in node.keywords:
                if keyword.arg in ("identifier", "setting_path", "runtime_key"):
                    continue
                for value in _string_constants_deep(keyword.value):
                    self._add(value, node.lineno, allow_single_word=True)

        self.generic_visit(node)


def _walk(root: pathlib.Path):
    """Iteruje po plikach, wchodząc także w dowiązania katalogowe."""
    import os

    for dirpath, _dirnames, filenames in os.walk(root, followlinks=True):
        for name in filenames:
            yield pathlib.Path(dirpath) / name


def extract_from_python(path: pathlib.Path) -> list[tuple[str, int]]:
    """Zwraca teksty interfejsu znalezione w pliku Pythona."""
    try:
        tree = ast.parse(path.read_text(encoding="utf-8"))
    except (SyntaxError, UnicodeDecodeError):
        return []
    extractor = _Extractor(path)
    extractor.visit(tree)
    return extractor.hits


_TOML_KEY = re.compile(r'^\s*(title|description)\s*=\s*"(.*)"\s*$')


def extract_from_metadata(path: pathlib.Path) -> list[tuple[str, int]]:
    """Zwraca tytuł i opis z plików `.kit`/`.toml` pakietów."""
    hits = []
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except (OSError, UnicodeDecodeError):
        return []
    for lineno, line in enumerate(lines, start=1):
        match = _TOML_KEY.match(line)
        if match and _looks_like_ui_text(match.group(2)):
            hits.append((match.group(2), lineno))
    return hits


def collect(roots: tuple[pathlib.Path, ...]) -> dict[str, dict]:
    """Zbiera wszystkie teksty i mapuje je na pliki źródłowe (podąża za dowiązaniami)."""
    catalog: dict[str, dict] = {}
    for root in roots:
        for path in _walk(root):
            if not path.is_file():
                continue
            if path.suffix == ".py" and "/tests/" not in str(path) and not path.name.startswith("test_"):
                hits = extract_from_python(path)
            elif path.suffix in (".kit", ".toml"):
                hits = extract_from_metadata(path)
            else:
                continue
            try:
                rel = path.relative_to(PROJECT_ROOT).as_posix()
            except ValueError:
                rel = str(path)
            for text, lineno in hits:
                entry = catalog.setdefault(text, {"files": set(), "lines": set()})
                entry["files"].add(rel)
                entry["lines"].add(lineno)
    return catalog


def main() -> int:
    """Uruchamia ekstrakcję i opcjonalnie zapisuje katalog."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", action="append", type=pathlib.Path, default=None)
    parser.add_argument("--write", action="store_true", help="Zapisz katalog en.json")
    parser.add_argument("--json", type=pathlib.Path, default=None, help="Ścieżka pliku wynikowego")
    parser.add_argument("--list", action="store_true", help="Wypisz wszystkie teksty")
    parser.add_argument(
        "--framework",
        action="store_true",
        help="Dołącz teksty rozszerzeń Kitu (extscache), żeby pokryć menu i okna frameworka",
    )
    args = parser.parse_args()

    roots = list(args.root) if args.root else list(DEFAULT_ROOTS)
    if args.framework and DEFAULT_FRAMEWORK_ROOT.is_dir():
        roots.append(DEFAULT_FRAMEWORK_ROOT)
    catalog = collect(tuple(roots))

    if args.list:
        for text in sorted(catalog):
            print(text)

    payload = {
        "language": "en",
        "comment": "Katalog tekstów źródłowych RTX Remix Linux. Klucz = tekst angielski w interfejsie.",
        "entries": {
            text: {"files": sorted(meta["files"]), "count": len(meta["lines"])}
            for text, meta in sorted(catalog.items())
        },
    }

    output = args.json or DEFAULT_OUTPUT
    if args.write:
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"Zapisano {len(catalog)} tekstów do {output}")
    else:
        print(f"Znaleziono {len(catalog)} unikalnych tekstów interfejsu w {len(roots)} katalogach.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
