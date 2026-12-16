#!/usr/bin/env bash
# Uruchamia zbudowany natywnie RTX Remix Toolkit na Linuksie.
#
# Użycie:
#   tools/run-toolkit.sh               # GUI
#   tools/run-toolkit.sh --headless    # bez okna, zamyka się po starcie
#   tools/run-toolkit.sh -- <argumenty Kitu>
#
# Skrypt sam ładuje tools/env.sh (wymuszenie GPU NVIDIA, PM_PACKAGES_ROOT).

set -euo pipefail

_SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
# shellcheck source=/dev/null
source "$_SCRIPT_DIR/env.sh"

# Poprawki przenośności pakietów Packman muszą być naniesione przed startem.
# Blad poprawek nie moze przejsc bez sladu (audyt W10): bez nich skrypty Kitu
# nie startuja ze sciezki ze spacjami.
if ! python3 "$RTX_REMIX_ROOT/tools/patches/apply_packman_patches.py" --quiet; then
    echo "BLAD: nie udalo sie nalozyc poprawek Packman (tools/patches/apply_packman_patches.py)" >&2
    exit 1
fi
# Czcionki z polskimi glifami powstają lokalnie (nie są częścią repozytorium).
# Ich brak nie blokuje startu (interfejs EN dziala), ale jest zglaszany.
if ! python3 "$RTX_REMIX_ROOT/tools/l10n/patch_fonts.py" >/dev/null; then
    echo "OSTRZEZENIE: nie przygotowano czcionek PL (tools/l10n/patch_fonts.py)" >&2
fi

_APP_SH="$RTX_REMIX_BUILD_DIR/linux-x86_64/release/lightspeed.app.trex.sh"
if [[ ! -x "$_APP_SH" ]]; then
    echo "Brak zbudowanej aplikacji: $_APP_SH" >&2
    echo "Zbuduj ją najpierw: tools/build.sh" >&2
    exit 1
fi

_headless=0
if [[ "${1:-}" == "--headless" ]]; then
    _headless=1
    shift
fi
if [[ "${1:-}" == "--" ]]; then
    shift
fi

# Skrypty uruchomieniowe Kitu wyliczają SCRIPT_DIR z niecytowanego $BASH_SOURCE, więc
# trzeba je wywołać ścieżką względną (bez spacji), a nie bezwzględną.
_APP_DIR="$(dirname "$_APP_SH")"
_APP_NAME="$(basename "$_APP_SH")"
cd "$_APP_DIR"

# Czcionka domyślna musi być ustawiona przed startem Kitu: atlas glifów powstaje
# wcześniej niż start rozszerzeń. Plik pochodzi z lokalnego katalogu danych.
_FONT_ARG=()
_L10N_FONT="$RTX_REMIX_L10N_FONT_DIR/NVIDIASans_A_Rg.ttf"
if [[ -f "$_L10N_FONT" ]]; then
    _FONT_ARG=(--/app/font/file="$_L10N_FONT")
fi

# Natywne narzędzia RTX IO (pakowanie/rozpakowanie mod.pkg) dla
# lightspeed.trex.rtxio.core; budowane przez tools/native/build_rtxio_tools.sh.
if [[ -z "${RTX_REMIX_RTXIO_TOOLS_DIR:-}" && -x "$RTX_REMIX_DATA_DIR/native/rtxio-tools/bin/RtxIoResourcePackager" ]]; then
    export RTX_REMIX_RTXIO_TOOLS_DIR="$RTX_REMIX_DATA_DIR/native/rtxio-tools/bin"
fi

# Prywatność domyślnie: zrzuty awarii Kit zostają lokalnie (pusty URL wysyłki),
# zgody Omniverse na dane wydajnościowe/użycia są wyłączone. Użytkownik może
# świadomie włączyć wysyłkę: RTX_REMIX_ALLOW_UPLOADS=1 (wtedy obowiązują
# ustawienia Kit / privacy.toml).
_PRIVACY_ARGS=()
if [[ "${RTX_REMIX_ALLOW_UPLOADS:-0}" != "1" ]]; then
    _PRIVACY_ARGS=(
        "--/crashreporter/url="
        --/crashreporter/skipOldDumpUpload=true
        --/crashreporter/preserveDump=true
        --/crashreporter/gatherUserStory=false
        --/privacy/performance=false
        --/privacy/usage=false
        --/privacy/personalization=false
        --/telemetry/enableAnonymousData=false
    )
fi

# Tryb headless zamyka aplikację jedną klatką po starcie, chyba że uruchamiamy skrypt
# (--exec), który ma dokończyć pracę i sam wywołać zamknięcie.
_has_exec=0
for _arg in "$@"; do
    if [[ "$_arg" == "--exec" ]]; then
        _has_exec=1
    fi
done

if ((_headless)) && ((_has_exec == 0)); then
    exec "./$_APP_NAME" --no-window --/app/quitAfter=1 "${_FONT_ARG[@]}" "${_PRIVACY_ARGS[@]}" "$@"
fi

exec "./$_APP_NAME" "${_FONT_ARG[@]}" "${_PRIVACY_ARGS[@]}" "$@"
