#!/usr/bin/env python3
"""Tworzy kopie czcionek z polskimi znakami w zakresie Latin-1.

Atlas glifów ImGui w Kit 110 obejmuje wyłącznie zakres 0x20–0xFF, więc znaki
spoza Latin-1 (ą, ć, ę, ł, ń, ś, ź, ż) wyświetlają się jako „?”. Skrypt kopiuje
czcionki aplikacji i dodaje w tablicy `cmap` mapowania tych znaków na wolne
kodepunkty 0x80–0x8F, wskazujące na istniejące glify. Warstwa lokalizacji
podmienia znaki na te kodepunkty wyłącznie podczas rysowania tekstu.

Użycie:
    tools/l10n/patch_fonts.py [--source DIR] [--output DIR]
"""

from __future__ import annotations

import argparse
import pathlib
import sys

from fontTools.ttLib import TTFont

PROJECT_ROOT = pathlib.Path(__file__).resolve().parents[2]
DEFAULT_SOURCE = PROJECT_ROOT / "sources/toolkit-remix/source/extensions/lightspeed.trex.app.resources/data/fonts"
DEFAULT_OUTPUT = PROJECT_ROOT / ".data" / "l10n" / "fonts"

# Znak -> kodepunkt pomocniczy (C1, wchodzi w zakres atlasu ImGui).
GLYPH_SLOTS: dict[str, int] = {
    "ą": 0x00A1,
    "Ą": 0x00A2,
    "ć": 0x00A3,
    "Ć": 0x00A4,
    "ę": 0x00A5,
    "Ę": 0x00A6,
    "ł": 0x00A7,
    "Ł": 0x00A8,
    "ń": 0x00A9,
    "Ń": 0x00AA,
    "ś": 0x00AB,
    "Ś": 0x00AC,
    "ź": 0x00AE,
    "Ź": 0x00AF,
    "ż": 0x00B0,
    "Ż": 0x00B1,
}


def patch_font(source: pathlib.Path, output: pathlib.Path) -> dict[str, int]:
    """Kopiuje czcionkę i dodaje mapowania glifów polskich znaków."""
    font = TTFont(str(source))
    added = {}
    for table in font["cmap"].tables:
        if table.platformID not in (0, 3):
            continue
        for char, slot in GLYPH_SLOTS.items():
            if ord(char) in table.cmap:
                table.cmap[slot] = table.cmap[ord(char)]
                added[char] = slot
    output.parent.mkdir(parents=True, exist_ok=True)
    font.save(str(output))
    return added


def main() -> int:
    """Przetwarza wszystkie czcionki z katalogu źródłowego."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=pathlib.Path, default=DEFAULT_SOURCE)
    parser.add_argument("--output", type=pathlib.Path, default=DEFAULT_OUTPUT)
    args = parser.parse_args()

    fonts = sorted(args.source.glob("*.ttf"))
    if not fonts:
        print(f"Brak czcionek w {args.source}", file=sys.stderr)
        return 1

    for font_path in fonts:
        target = args.output / font_path.name
        if target.is_file() and target.stat().st_mtime >= font_path.stat().st_mtime:
            print(f"{font_path.name}: aktualne")
            continue
        added = patch_font(font_path, target)
        print(f"{font_path.name}: dodano {len(added)} mapowań glifów")
    print(f"Zapisano czcionki w {args.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
