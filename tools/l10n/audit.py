#!/usr/bin/env python3
"""Audyt katalogów tłumaczeń: braki, nieaktualne wpisy, placeholdery, liczebniki.

Użycie:
    tools/l10n/audit.py                # pełny raport
    tools/l10n/audit.py --json plik    # zapis raportu w JSON
    tools/l10n/audit.py --fail-on-missing
"""

from __future__ import annotations

import argparse
import json
import pathlib
import re
import sys

PROJECT_ROOT = pathlib.Path(__file__).resolve().parents[2]
CATALOG_DIR = (
    PROJECT_ROOT / "sources" / "toolkit-remix" / "source" / "extensions" / "lightspeed.l10n" / "data" / "l10n"
)
BATCHES_DIR = PROJECT_ROOT / "tools" / "l10n" / "batches"
PLACEHOLDER = re.compile(r"\{[A-Za-z0-9_]*\}|%[sdifr]")
# Wpisy techniczne, których nie tłumaczymy (markery wewnętrzne, nazwy typów).
IGNORED = {
    "##delete",
    "##restore",
    "ComfyUISubmit:{}",
    "TreeViewBranch{}",
    "Window/{}",
    "Resultor plugin {}",
    "Resultor plugin(s)",
    "Selector plugin {}",
    "Sub context plugin {}",
}


def load_json(path: pathlib.Path) -> dict:
    """Wczytuje plik JSON."""
    return json.loads(path.read_text(encoding="utf-8"))


def compare_snapshot(english: dict, snapshot_path: pathlib.Path) -> tuple[list[str], list[str]]:
    """Porównuje bieżące teksty źródłowe z zapisanym stanem (nowe/usunięte)."""
    current = set(english)
    if not snapshot_path.is_file():
        snapshot_path.parent.mkdir(parents=True, exist_ok=True)
        snapshot_path.write_text(json.dumps(sorted(current), ensure_ascii=False, indent=0) + "\n", encoding="utf-8")
        return [], []
    previous = set(json.loads(snapshot_path.read_text(encoding="utf-8")))
    snapshot_path.write_text(json.dumps(sorted(current), ensure_ascii=False, indent=0) + "\n", encoding="utf-8")
    return sorted(current - previous), sorted(previous - current)


def audit(language: str) -> dict:
    """Zbiera statystyki i problemy dla jednego języka."""
    english = load_json(CATALOG_DIR / "en.json")["entries"]
    target = load_json(CATALOG_DIR / f"{language}.json")
    entries = target.get("entries", {})
    meta = target.get("meta", {})

    snapshot_path = PROJECT_ROOT / ".data" / "l10n" / "source-snapshot.json"
    added, removed = compare_snapshot(english, snapshot_path)

    missing = sorted(text for text in english if text not in entries and text.strip() not in entries)
    missing = [text for text in missing if text not in IGNORED]
    missing_toolkit = [t for t in missing if any("toolkit-remix" in p for p in english[t]["files"])]
    missing_framework = [t for t in missing if t not in missing_toolkit]

    obsolete = sorted(text for text in entries if text not in english)
    placeholder_errors = []
    for source, translation in entries.items():
        source_tokens = PLACEHOLDER.findall(source)
        translation_tokens = PLACEHOLDER.findall(translation)
        if len(translation_tokens) > len(source_tokens):
            placeholder_errors.append({"source": source, "translation": translation})

    plurals = target.get("plurals", [])
    plural_errors = []
    for plural in plurals:
        forms = plural.get("forms", {})
        if set(forms) != {"one", "few", "many"}:
            plural_errors.append(plural)
        if sum(1 for form in forms.values() if "{n}" in form) < 1:
            plural_errors.append(plural)

    total = len(english)
    covered = total - len(missing)
    return {
        "language": language,
        "meta": meta,
        "total": total,
        "translated": covered,
        "coverage_percent": round(100.0 * covered / total, 1) if total else 0.0,
        "missing": missing,
        "missing_toolkit": missing_toolkit,
        "missing_framework": missing_framework,
        "obsolete": obsolete,
        "source_added": added,
        "source_removed": removed,
        "placeholder_errors": placeholder_errors,
        "plural_entries": len(plurals),
        "plural_errors": plural_errors,
    }


def print_report(report: dict) -> None:
    """Wypisuje czytelny raport w konsoli."""
    print(f"Język: {report['language']} ({report['meta'].get('name', '?')})")
    print(f"Teksty źródłowe: {report['total']}")
    print(f"Przetłumaczone:  {report['translated']} ({report['coverage_percent']}%)")
    print(f"Brakujące:       {len(report['missing'])} "
          f"(RTX Remix: {len(report['missing_toolkit'])}, Kit/framework: {len(report['missing_framework'])})")
    print(f"Poza źródłami:   {len(report['obsolete'])} (dodatkowe wpisy runtime)")
    print(f"Nowe teksty źródłowe od ostatniego audytu: {len(report['source_added'])}")
    print(f"Usunięte teksty źródłowe: {len(report['source_removed'])}")
    print(f"Błędy placeholderów: {len(report['placeholder_errors'])}")
    print(f"Liczebniki: {report['plural_entries']} wpisów, błędy: {len(report['plural_errors'])}")


def main() -> int:
    """Uruchamia audyt i opcjonalnie zapisuje raport JSON."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--language", default="pl")
    parser.add_argument("--json", type=pathlib.Path, default=None)
    parser.add_argument("--fail-on-missing", action="store_true")
    args = parser.parse_args()

    report = audit(args.language)
    print_report(report)

    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"Raport JSON: {args.json}")

    problems = report["placeholder_errors"] or report["plural_errors"]
    if problems:
        return 1
    if args.fail_on_missing and report["missing"]:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
