#!/usr/bin/env python3
"""Idempotentne nakładanie poprawek na pakiety Packman.

Pakiety w `.data/packman/chk` są pobierane ponownie przy zmianie wersji, więc
poprawki przenośności nie mogą być nanoszone ręcznie. Ten skrypt opisuje każdą
poprawkę jako parę „tekst zastany → tekst docelowy" i przy każdym uruchomieniu:

* nanosi poprawkę, jeśli w pliku jest jeszcze tekst zastany (tworzy kopię `.orig`),
* pomija plik, jeśli poprawka już jest (idempotencja),
* zgłasza ostrzeżenie, jeśli nie ma ani jednego, ani drugiego (zmiana upstream).

Uruchomienie: `tools/patches/apply_packman_patches.py [--check] [--strict]`.
Kod wyjścia 1 oznacza problem tylko z `--check` lub `--strict`.
"""

from __future__ import annotations

import argparse
import dataclasses
import pathlib
import shutil
import sys

PROJECT_ROOT = pathlib.Path(__file__).resolve().parents[2]
DEFAULT_PACKAGES_ROOT = PROJECT_ROOT / ".data" / "packman"
PACKAGES_SUBDIR = "chk"

SCRIPT_DIR_OLD = "SCRIPT_DIR=$(dirname ${BASH_SOURCE})"
SCRIPT_DIR_NEW = 'SCRIPT_DIR=$(dirname "${BASH_SOURCE[0]}")'


@dataclasses.dataclass(frozen=True)
class Patch:
    """Pojedyncza zamiana tekstu w plikach pasujących do wzorca."""

    name: str
    pattern: str
    old: str
    new: str


PATCHES: tuple[Patch, ...] = (
    Patch(
        name="kit premake5-public SCRIPT_DIR quoting",
        pattern="chk/kit-kernel/*/dev/premake5-public.lua",
        old=SCRIPT_DIR_OLD,
        new=SCRIPT_DIR_NEW,
    ),
    Patch(
        name="repo_kit_tools premake5-kit SCRIPT_DIR quoting",
        pattern="chk/repo_kit_tools/*/kit-template/premake5-kit.lua",
        old=SCRIPT_DIR_OLD,
        new=SCRIPT_DIR_NEW,
    ),
    Patch(
        name="repo_kit_tools pull_kit_sdk SCRIPT_DIR quoting",
        pattern="chk/repo_kit_tools/*/kit-template/tools/autopull/pull_extensions/*/pull_kit_sdk.sh",
        old=SCRIPT_DIR_OLD,
        new=SCRIPT_DIR_NEW,
    ),
    Patch(
        name="repo_kit_tools pull_app SCRIPT_DIR quoting",
        pattern="chk/repo_kit_tools/*/kit-template/tools/autopull/pull_app/pull_app.sh",
        old=SCRIPT_DIR_OLD,
        new=SCRIPT_DIR_NEW,
    ),
    Patch(
        name="repo_kit_tools write_version_file quoting",
        pattern="chk/repo_kit_tools/*/kit-template/premake5-kit.lua",
        old='        cmd = "bash "..path_to_root.."/repo.sh build_number -o "..dir.."/VERSION"',
        new='        cmd = "bash \\""..path_to_root.."/repo.sh\\" build_number -o \\""..dir.."/VERSION\\""',
    ),
)


@dataclasses.dataclass
class PatchResult:
    """Wynik naniesienia poprawki na jeden plik."""

    path: pathlib.Path
    state: str


def _backup(path: pathlib.Path) -> None:
    """Tworzy kopię `.orig` przy pierwszej modyfikacji pliku."""
    backup = path.with_name(path.name + ".orig")
    if not backup.exists():
        shutil.copy2(path, backup)


def apply_patch(patch: Patch, packages_root: pathlib.Path, check_only: bool) -> list[PatchResult]:
    """Nanosi jedną poprawkę na wszystkie pasujące pliki."""
    results = []
    for path in sorted(packages_root.glob(patch.pattern)):
        if path.name.endswith(".orig"):
            continue
        text = path.read_text(encoding="utf-8")
        if patch.new in text and patch.old not in text:
            results.append(PatchResult(path, "up-to-date"))
            continue
        if patch.old not in text:
            results.append(PatchResult(path, "pattern-missing"))
            continue
        if not check_only:
            _backup(path)
            path.write_text(text.replace(patch.old, patch.new), encoding="utf-8")
        results.append(PatchResult(path, "patched"))
    return results


def main() -> int:
    """Nakłada wszystkie poprawki i raportuje stan każdego pliku."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--packages-root", type=pathlib.Path, default=DEFAULT_PACKAGES_ROOT)
    parser.add_argument("--check", action="store_true", help="Tylko sprawdź, nie modyfikuj plików")
    parser.add_argument("--strict", action="store_true", help="Kod wyjścia 1 również dla brakujących wzorców")
    parser.add_argument("--quiet", action="store_true", help="Raportuj tylko zmiany i problemy")
    args = parser.parse_args()

    packages_root = args.packages_root
    if not packages_root.is_dir():
        print(f"Brak katalogu pakietów Packman: {packages_root}", file=sys.stderr)
        return 1

    changed = 0
    missing = 0
    for patch in PATCHES:
        for result in apply_patch(patch, packages_root, args.check):
            if result.state == "patched":
                changed += 1
                print(f"[patch] {patch.name}: {result.path}")
            elif result.state == "pattern-missing":
                missing += 1
                print(f"[warn] {patch.name}: wzorzec nie znaleziony w {result.path}", file=sys.stderr)
            elif not args.quiet:
                print(f"[ ok ] {patch.name}: {result.path}")

    if not changed and not missing and not args.quiet:
        print("Wszystkie poprawki Packman są już naniesione.")

    if missing and args.strict:
        return 1
    if changed and args.check:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
