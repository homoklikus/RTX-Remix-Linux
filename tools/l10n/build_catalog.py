#!/usr/bin/env python3
"""Buduje i weryfikuje katalogi tłumaczeń RTX Remix z plików partii (batches).

Pliki źródłowe tłumaczeń leżą w `tools/l10n/batches/*.json` (para
„tekst angielski → tekst polski”). Skrypt scala je, sprawdza placeholdery
i zapisuje katalog docelowy `data/l10n/<język>.json` używany przez aplikację.

Użycie:
    tools/l10n/build_catalog.py            # zbuduj pl.json
    tools/l10n/build_catalog.py --check    # tylko weryfikacja (kod 1 przy błędzie)
    tools/l10n/build_catalog.py --report   # raport pokrycia i brakujących tekstów
"""

from __future__ import annotations

import argparse
import json
import pathlib
import re
import sys

PROJECT_ROOT = pathlib.Path(__file__).resolve().parents[2]
BATCHES_DIR = PROJECT_ROOT / "tools" / "l10n" / "batches"
CATALOG_DIR = (
    PROJECT_ROOT / "sources" / "toolkit-remix" / "source" / "extensions" / "lightspeed.l10n" / "data" / "l10n"
)
LANGUAGE = "pl"

_PLACEHOLDER = re.compile(r"\{[A-Za-z0-9_]*\}|%[sdifr]|\$\{[^}]+\}")


def load_batches() -> dict[str, str]:
    """Scala wszystkie pliki partii w jeden słownik tłumaczeń."""
    merged: dict[str, str] = {}
    for path in sorted(BATCHES_DIR.glob("*.json")):
        data = json.loads(path.read_text(encoding="utf-8"))
        for source, translation in data.items():
            merged[source] = translation
            stripped = source.strip()
            if stripped != source and stripped not in merged:
                merged[stripped] = translation
    return merged


def placeholder_counts(text: str) -> dict[str, int]:
    """Zwraca liczbę wystąpień każdego rodzaju placeholdera."""
    counts: dict[str, int] = {}
    for token in _PLACEHOLDER.findall(text):
        counts[token] = counts.get(token, 0) + 1
    return counts


def validate(translations: dict[str, str]) -> list[str]:
    """Zwraca listę błędów placeholderów (więcej placeholderów niż w źródle)."""
    errors = []
    for source, translation in translations.items():
        source_counts = placeholder_counts(source)
        translation_counts = placeholder_counts(translation)
        source_total = sum(source_counts.values())
        translation_total = sum(translation_counts.values())
        if translation_total > source_total:
            errors.append(
                f"za dużo placeholderów: {source!r} -> {translation!r} "
                f"({translation_total} > {source_total})"
            )
        for token, count in translation_counts.items():
            if token.startswith("$"):
                continue
            if count > source_counts.get(token, 0) and token not in ("{}", "%s"):
                errors.append(f"nieznany placeholder {token!r}: {source!r} -> {translation!r}")
    return errors


def load_english() -> dict:
    """Wczytuje katalog tekstów źródłowych."""
    path = CATALOG_DIR / "en.json"
    return json.loads(path.read_text(encoding="utf-8"))["entries"]


def write_catalog(translations: dict[str, str]) -> pathlib.Path:
    """Zapisuje katalog języka z metadanymi i sekcją liczebników."""
    payload = {
        "language": LANGUAGE,
        "meta": {
            "name": "Polski",
            "name_en": "Polish",
            "locale": "pl_PL",
            "source_catalog": "en.json",
            "comment": "Tłumaczenia interfejsu RTX Remix Linux. Klucz = tekst angielski.",
            "glyph_map": {
                "ą": 0xA1, "Ą": 0xA2, "ć": 0xA3, "Ć": 0xA4, "ę": 0xA5, "Ę": 0xA6,
                "ł": 0xA7, "Ł": 0xA8, "ń": 0xA9, "Ń": 0xAA, "ś": 0xAB, "Ś": 0xAC,
                "ź": 0xAE, "Ź": 0xAF, "ż": 0xB0, "Ż": 0xB1,
            },
        },
        "plurals": [
            {
                "en_one": "1 asset",
                "en_other": "{n} assets",
                "forms": {"one": "1 zasób", "few": "{n} zasoby", "many": "{n} zasobów"},
            },
            {
                "en_one": "1 project",
                "en_other": "{n} projects",
                "forms": {"one": "1 projekt", "few": "{n} projekty", "many": "{n} projektów"},
            },
            {
                "en_one": "1 file",
                "en_other": "{n} files",
                "forms": {"one": "1 plik", "few": "{n} pliki", "many": "{n} plików"},
            },
            {
                "en_one": "1 texture",
                "en_other": "{n} textures",
                "forms": {"one": "1 tekstura", "few": "{n} tekstury", "many": "{n} tekstur"},
            },
            {
                "en_one": "1 material",
                "en_other": "{n} materials",
                "forms": {"one": "1 materiał", "few": "{n} materiały", "many": "{n} materiałów"},
            },
            {
                "en_one": "1 layer",
                "en_other": "{n} layers",
                "forms": {"one": "1 warstwa", "few": "{n} warstwy", "many": "{n} warstw"},
            },
            {
                "en_one": "1 prim",
                "en_other": "{n} prims",
                "forms": {"one": "1 prim", "few": "{n} primy", "many": "{n} primów"},
            },
            {
                "en_one": "1 model",
                "en_other": "{n} models",
                "forms": {"one": "1 model", "few": "{n} modele", "many": "{n} modeli"},
            },
        ],
        "entries": dict(sorted(translations.items())),
    }
    CATALOG_DIR.mkdir(parents=True, exist_ok=True)
    path = CATALOG_DIR / f"{LANGUAGE}.json"
    path.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return path


def report(translations: dict[str, str]) -> int:
    """Wypisuje raport pokrycia i zapisuje listę brakujących tekstów."""
    english = load_english()
    translated = [text for text in english if text in translations or text.strip() in translations]
    missing = [text for text in english if text not in translations and text.strip() not in translations]
    toolkit_missing = [
        text for text in missing if any("toolkit-remix" in path for path in english[text]["files"])
    ]
    framework_missing = [text for text in missing if text not in toolkit_missing]

    out_dir = PROJECT_ROOT / ".data" / "l10n"
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "missing-pl.txt").write_text("\n".join(sorted(missing)) + "\n", encoding="utf-8")

    total = len(english)
    percent = (100.0 * len(translated) / total) if total else 0.0
    print(f"Katalog źródłowy: {total} tekstów")
    print(f"Przetłumaczone:   {len(translated)} ({percent:.1f}%)")
    print(f"Brakujące:        {len(missing)} (RTX Remix: {len(toolkit_missing)}, Kit/framework: {len(framework_missing)})")
    print(f"Lista braków:     {out_dir / 'missing-pl.txt'}")
    return 0


def main() -> int:
    """Uruchamia budowę, weryfikację lub raport."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Tylko weryfikuj placeholdery")
    parser.add_argument("--report", action="store_true", help="Pokaż raport pokrycia")
    args = parser.parse_args()

    translations = load_batches()
    errors = validate(translations)
    for error in errors:
        print(f"[błąd] {error}", file=sys.stderr)

    if args.report:
        return report(translations) or (1 if errors else 0)

    if args.check:
        print(f"Sprawdzono {len(translations)} tłumaczeń; błędów: {len(errors)}")
        return 1 if errors else 0

    path = write_catalog(translations)
    print(f"Zapisano {len(translations)} tłumaczeń do {path}")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
