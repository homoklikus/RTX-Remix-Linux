#!/usr/bin/env bash
# Wspólne środowisko projektu natywnego portu RTX Remix Toolkit na Linuksa.
# Wszystkie ścieżki są wyliczane względem położenia tego pliku - brak ścieżek
# bezwzględnych zapisanych na sztywno.
#
# Użycie:  source tools/env.sh
#
# Zmienne, które można nadpisać z zewnątrz:
#   RTX_REMIX_DATA_DIR   - katalog na duże dane (domyślnie <root>/.data)
#   RTX_REMIX_GPU        - indeks GPU NVIDIA do użycia (domyślnie 0)

# Plik jest dolaczany przez `source`, rowniez w interaktywnym terminalu, wiec
# nie zmienia opcji powloki (set -e/-u zamykaloby terminal uzytkownika przy
# pierwszym bledzie - audyt W10). Skrypty wywolujace maja wlasne `set -euo`.

if [[ -n "${RTX_REMIX_ENV_LOADED:-}" ]]; then
    return 0
fi
RTX_REMIX_ENV_LOADED=1

_RTX_TOOLS_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
export RTX_REMIX_ROOT="$(cd "$_RTX_TOOLS_DIR/.." && pwd -P)"
export RTX_REMIX_DATA_DIR="${RTX_REMIX_DATA_DIR:-$RTX_REMIX_ROOT/.data}"
export RTX_REMIX_SOURCES_DIR="$RTX_REMIX_ROOT/sources"
export RTX_REMIX_TOOLKIT_DIR="$RTX_REMIX_SOURCES_DIR/toolkit-remix"
export RTX_REMIX_BUILD_DIR="$RTX_REMIX_DATA_DIR/work/toolkit-build"
export RTX_REMIX_RTX_DIR="$RTX_REMIX_SOURCES_DIR/rtx-remix"
export RTX_REMIX_LOG_DIR="$RTX_REMIX_ROOT/logs"
export RTX_REMIX_L10N_FONT_DIR="$RTX_REMIX_DATA_DIR/l10n/fonts"

mkdir -p "$RTX_REMIX_DATA_DIR" "$RTX_REMIX_LOG_DIR"

# Cache pakietów packman trzymamy poza katalogiem źródeł (duże pliki).
export PM_PACKAGES_ROOT="${PM_PACKAGES_ROOT:-$RTX_REMIX_DATA_DIR/packman}"

# Kit/Omniverse: cache pobranych rozszerzeń z rejestru.
export XDG_CACHE_HOME="${XDG_CACHE_HOME:-$HOME/.cache}"

# HdRemix: cache przekonwertowanych tekstur (.kmg). Domyslnie runtime uzywa
# $XDG_CACHE_HOME/hdremix-linux/textures (do etapu 7: /tmp, czyli tmpfs w RAM
# i bez limitu). Skrypty projektu trzymaja go w .data. Limit:
# HDREMIX_TEXTURE_CACHE_MAX_MB (domyslnie 2048).
export HDREMIX_TEXTURE_CACHE_DIR="${HDREMIX_TEXTURE_CACHE_DIR:-$RTX_REMIX_DATA_DIR/cache/hdremix-textures}"

# Wymuszenie karty NVIDIA (system ma też iGPU AMD, Kit potrafi wybrać RADV).
export RTX_REMIX_GPU="${RTX_REMIX_GPU:-0}"
if command -v nvidia-smi >/dev/null 2>&1; then
    _nv_uuid="$(nvidia-smi --query-gpu=uuid --format=csv,noheader -i "$RTX_REMIX_GPU" 2>/dev/null | head -1 || true)"
    if [[ -n "${_nv_uuid:-}" ]]; then
        export VK_ICD_FILENAMES="${VK_ICD_FILENAMES:-/usr/share/vulkan/icd.d/nvidia_icd.json}"
        export __NV_PRIME_RENDER_OFFLOAD=1
        export __VK_LAYER_NV_optimus=NVIDIA_only
        export __GLX_VENDOR_LIBRARY_NAME=nvidia
    fi
    unset _nv_uuid
fi

# Kit wypisuje dużo logów; poziom można podnieść przez RTX_REMIX_LOG_LEVEL.
export CARB_LOG_LEVEL="${CARB_LOG_LEVEL:-warn}"

if [[ -x "$RTX_REMIX_TOOLKIT_DIR/repo.sh" ]]; then
    export PATH="$RTX_REMIX_TOOLKIT_DIR:$PATH"
fi

# rtx_import_session_env: graphical session variables for GUI tests started outside the session
# (job runners, cron, ssh). After suspend/resume a runner may lose them; Kit then has no
# window and crashes in ImGui (stage 5 regression). Fills XDG_RUNTIME_DIR, WAYLAND_DISPLAY,
# DISPLAY and XAUTHORITY only where empty; returns 1 when there is still no display.
rtx_import_session_env() {
    local uid; uid="$(id -u)"
    export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$uid}"
    if [[ -z "${WAYLAND_DISPLAY:-}" && -S "$XDG_RUNTIME_DIR/wayland-0" ]]; then
        export WAYLAND_DISPLAY=wayland-0
    fi
    if [[ -z "${DISPLAY:-}" ]]; then
        local xw; xw="$(pgrep -u "$uid" -a Xwayland 2>/dev/null | grep -oE ' :[0-9]+' | head -1 | tr -d ' ')"
        [[ -n "$xw" ]] && export DISPLAY="$xw"
    fi
    if [[ -z "${XAUTHORITY:-}" ]]; then
        local xa; xa="$(find "$XDG_RUNTIME_DIR" -maxdepth 1 -name 'xauth_*' 2>/dev/null | head -1)"
        [[ -n "$xa" ]] && export XAUTHORITY="$xa"
    fi
    if [[ -z "${DBUS_SESSION_BUS_ADDRESS:-}" && -S "$XDG_RUNTIME_DIR/bus" ]]; then
        export DBUS_SESSION_BUS_ADDRESS="unix:path=$XDG_RUNTIME_DIR/bus"
    fi
    [[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]]
}
