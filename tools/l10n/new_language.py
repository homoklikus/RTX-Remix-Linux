#!/usr/bin/env python3
"""Dodaje nowy język do systemu lokalizacji.

Tworzy pusty katalog `data/l10n/<kod>.json`, dopisuje język do
`data/l10n/languages.json` i wypisuje listę tekstów do przetłumaczenia.

Użycie:
    tools/l10n/new_language.py --code de --name Deutsch --locale de_DE
"""

from __future__ import annotations

import argparse
import json
import pathlib
import sys

PROJECT_ROOT = pathlib.Path(__file__).resolve().parents[2]
CATALOG_DIR = (
    PROJECT_ROOT / "sources" / "toolkit-remix" / "source" / "extensions" / "lightspeed.l10n" / "data" / "l10n"
)


def main() -> int:
    """Tworzy pliki nowego języka."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--code", required=True, help="Kod języka, np. de")
    parser.add_argument("--name", required=True, help="Nazwa w tym języku, np. Deutsch")
    parser.add_argument("--name-en", default=None, help="Nazwa po angielsku (domyślnie = --name)")
    parser.add_argument("--locale", default=None, help="Locale POSIX, np. de_DE")
    args = parser.parse_args()

    languages_path = CATALOG_DIR / "languages.json"
    languages = json.loads(languages_path.read_text(encoding="utf-8"))
    codes = {item["code"] for item in languages["languages"]}
    if args.code in codes:
        print(f"Język {args.code} już istnieje.", file=sys.stderr)
        return 1

    languages["languages"].append(
        {
            "code": args.code,
            "name": args.name,
            "name_en": args.name_en or args.name,
            "locale": args.locale or args.code,
        }
    )
    languages_path.write_text(json.dumps(languages, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    catalog_path = CATALOG_DIR / f"{args.code}.json"
    catalog = {
        "language": args.code,
        "meta": {"name": args.name, "name_en": args.name_en or args.name, "locale": args.locale or args.code},
        "plurals": [],
        "entries": {},
    }
    catalog_path.write_text(json.dumps(catalog, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    english = json.loads((CATALOG_DIR / "en.json").read_text(encoding="utf-8"))["entries"]
    missing_path = PROJECT_ROOT / ".data" / "l10n" / f"missing-{args.code}.txt"
    missing_path.parent.mkdir(parents=True, exist_ok=True)
    missing_path.write_text("\n".join(sorted(english)) + "\n", encoding="utf-8")

    print(f"Utworzono {catalog_path}")
    print(f"Lista tekstów do tłumaczenia: {missing_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
