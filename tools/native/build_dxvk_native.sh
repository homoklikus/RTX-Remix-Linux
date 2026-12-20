#!/usr/bin/env bash
# Kompiluje natywna (linuxowa) czesc dxvk-remix: rdzen DXVK + moduly rtx_render.
#
# Skrypt nie zastepuje build systemu meson (wymaga pakietow Windows), tylko
# kompiluje zweryfikowany podzbior i zapisuje raport. Sluzy do iteracyjnego
# usuwania zaleznosci platformowych. Pliki wymagajace Windows (overlay,
# file watch, NVAPI, NGX, Reflex) sa jawnie wylaczone i odnotowane w raporcie.
set -euo pipefail

_SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
# shellcheck source=/dev/null
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/native_flags.sh"
ROOT="$(cd "$_SCRIPT_DIR/../.." && pwd -P)"
SRC="${NATIVE_SRC_DIR:-$ROOT/sources/dxvk-remix}"  # NATIVE_SRC_DIR: another checkout (e.g. a bisect worktree)
OUT="${NATIVE_BUILD_DIR:-$ROOT/.data/native/dxvk-core}"
# NATIVE_SANITIZE=1 wlacza AddressSanitizer (diagnostyka uszkodzen pamieci).
SAN_FLAGS=()
if [[ "${NATIVE_SANITIZE:-0}" != "0" && "${NATIVE_SANITIZE:-0}" != "false" && -n "${NATIVE_SANITIZE:-}" ]]; then
  _san="${NATIVE_SANITIZE}"
  if [[ "$_san" == "1" || "$_san" == "true" ]]; then
    _san="address"
  fi
  SAN_FLAGS=(-fsanitize="$_san" -fno-omit-frame-pointer -O1)
  if [[ "$_san" == *undefined* ]]; then
    SAN_FLAGS+=(-fno-sanitize-recover=all)
  fi
  unset _san
fi
OBJ="$OUT/obj"
SHADERS="${NATIVE_SHADERS_DIR:-$ROOT/.data/native/dxvk-shaders}"  # NATIVE_SHADERS_DIR: alternative shader headers (native Slang build)

mkdir -p "$OBJ"

INC=(
  -I"$SRC/src"
  -I"$SRC/src/d3d9"
  -I"$SRC/src/lssusd"
  -I"$SRC/src/util"
  -I"$SRC/src/dxvk"
  -I"$SRC/src/dxvk/rtx_render"
  -I"$SRC/src/dxvk/shaders"
  -I"$SRC/src/usd-plugins/usdg/include"
  -I"$SRC/include"
  -I"$SRC/include/platform"
  -I"$SRC/public/include"
  -I"$SRC/submodules"
  -I"$SRC/submodules/rtxdi/rtxdi-sdk/include"
  -I"$SRC/submodules/dlss/include"
  -I"$SRC/submodules/nrc/Include"
  -I"$SRC/submodules/nvapi"
  -I"$SRC/src/tracy"
  -I"$ROOT/.data/src/OpenUSD-25.11"
  -I"$ROOT/.data/src/oneTBB-2021.13.0/include"
  -I"$ROOT/sources/nrd/Include"
  -I"$USD_CONFIG_INC"
  -I"$OUT"
  -I"$SHADERS"
  -I"$ROOT/.data/native/dxvk-fonts"
  -I"$ROOT/.data/native/dxvk-mdl"
)
DEFS=(-DNOMINMAX -D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR -DNDEBUG)
# Beta extensions as upstream meson.build (VK_NV_present_metering); NATIVE_BETA=0 builds without them.
[[ "${NATIVE_BETA:-1}" == 1 ]] && DEFS+=(-DVK_ENABLE_BETA_EXTENSIONS)
SIMD=("${NATIVE_ARCH_FLAGS[@]}")

# RTX IO na Linuksie: dekompresja paczek .pkg (GDeflate 1.0) na CPU przez
# rtx_io_gdeflate_linux.cpp + libdeflate (fork NVIDIA z GDEFLATE). Obiekty
# libdeflate trafiaja do archiwum, wiec linkowanie odbiorcow sie nie zmienia.
GDEFLATE_OUT="$ROOT/.data/native/gdeflate"
if [[ ! -f "$GDEFLATE_OUT/libgdeflate.a" ]]; then
  "$_SCRIPT_DIR/build_gdeflate.sh"
fi
INC+=(-I"$ROOT/.data/src/DirectStorage/GDeflate/3rdparty/libdeflate")
DEFS+=(-DWITH_GDEFLATE_CPU)
# RTX IO loader (rtx.io.enabled): Linux backend rtx_io_linux.cpp, GPU
# decompression through VK_NV_memory_decompression, CPU decoding otherwise.
DEFS+=(-DWITH_RTXIO)
# Crash reports (util_sentry_linux.cpp): sentry-native 0.15.3, breakpad backend,
# no network transport; built by build_sentry_native.sh.
SENTRY_OUT="$ROOT/.data/native/sentry-native"
if [[ ! -f "$SENTRY_OUT/lib/libsentry.a" ]]; then
  "$_SCRIPT_DIR/build_sentry_native.sh"
fi
INC+=(-I"$SENTRY_OUT/include")
DEFS+=(-DSENTRY_API=)
# OpenXR (dxvk_openxr_linux.cpp): headers of the Khronos OpenXR SDK 1.1.65
# (Apache-2.0); the loader is opened at run time (libopenxr_loader.so.1).
OPENXR_INC="$ROOT/.data/tools/openxr-sdk-1.1.65/include"
if [[ -f "$OPENXR_INC/openxr/openxr_platform.h" ]]; then
  INC+=(-I"$OPENXR_INC")
  DEFS+=(-DDXVK_OPENXR_LINUX)
else
  echo "UWAGA: brak naglowkow OpenXR ($OPENXR_INC) - dostawca rozszerzen OpenXR pominiety" >&2
  OPENXR_MISSING=1
fi
# Aftermath na Linuksie: oficjalne naglowki rtx-remix-aftermath (packman,
# .data/deps/aftermath-headers). Biblioteka nie jest dolaczana; runtime uzywa
# kopii juz zaladowanej w procesie (Kit) albo wskazanej w RTX_AFTERMATH_LIB.
AFTERMATH_INC="$ROOT/.data/deps/aftermath-headers/include"
if [[ -f "$AFTERMATH_INC/GFSDK_Aftermath_GpuCrashDump.h" ]]; then
  INC+=(-I"$AFTERMATH_INC")
  DEFS+=(-DDXVK_AFTERMATH_LINUX)
fi
CXXFLAGS=(-std=c++17 -fPIC -O2 -g -w -Wno-changes-meaning "${SAN_FLAGS[@]}" -include "$SRC/src/util/platform/win32_compat.h" "${INC[@]}" "${DEFS[@]}" "${SIMD[@]}")
# Kod portu (pliki *_linux*, posix, inotify, hdremix-linux) jest kompilowany z
# ostrzezeniami (audyt W6); kod upstream pisany pod MSVC zostaje z -w.
CXXFLAGS_PORT=(-std=c++17 -fPIC -O2 -g "${NATIVE_PORT_WARN_FLAGS[@]}" -Wno-changes-meaning "${SAN_FLAGS[@]}" -include "$SRC/src/util/platform/win32_compat.h" "${INC[@]}" "${DEFS[@]}" "${SIMD[@]}")
is_port_file() {
  case "$1" in
    *_linux.cpp|*_linux.h|*linux*/*|*util_posix_*|*util_inotify_*|*_unavailable.cpp|*rtx_small_linux_backends.cpp) return 0 ;;
  esac
  return 1
}

# Independent NRC (rtx_nrc_linux.cpp): compute shaders -> SPIR-V headers in $OUT/nrc_linux.
"$_SCRIPT_DIR/build_nrc_linux_shaders.sh" "$OUT"

# version.h generowany przez meson.
cat > "$OUT/version.h" <<'EOF'
#pragma once
#define DXVK_VERSION "remix-main-linux-port"
EOF

EXCLUDED=(
  "src/dxvk/rtx_render/rtx_overlay_window.cpp"       # Win32 layered window
  "src/dxvk/rtx_render/rtx_system_info.cpp"          # RtlGetVersion/Windows
  "src/dxvk/rtx_render/rtx_reflex.cpp"               # NVIDIA Reflex (NvLL)
  "src/dxvk/rtx_render/rtx_io.cpp"                   # rtxio.dll (zastapione przez rtx_io_linux.cpp)
  "src/dxvk/rtx_render/rtx_file_watch.cpp"           # ReadDirectoryChangesW (zastapione przez inotify)
  "src/dxvk/rtx_render/rtx_gpu_profile.cpp"          # NVAPI
  "src/dxvk/platform/dxvk_win32_exts.cpp"           # Win32 WSI (zastapione przez Linux offscreen)
  "src/dxvk/rtx_render/rtx_xess.cpp"                 # Intel XeSS (zastapione przez warstwe Linux)
  "src/dxvk/rtx_render/rtx_ngx_wrapper.cpp"          # NGX DLSS/NR SDK (zastapione przez warstwe Linux)
  "src/dxvk/dxvk_openvr.cpp"                         # VR (Windows)
  "src/dxvk/dxvk_openxr.cpp"                         # VR (Windows)
  "src/dxvk/hud/dxvk_hud_renderer.cpp"              # wymaga wygenerowanych czcionek
  "src/dxvk/imgui/dxvk_imgui.cpp"                    # overlay Win32 (zastapione przez dxvk_imgui_linux.cpp)
  "src/dxvk/imgui/imgui_impl_win32.cpp"              # Win32 input
  "src/dxvk/imgui/imgui_demo.cpp"                    # demo UI
  "src/dxvk/imgui/implot_demo.cpp"                   # demo UI
  "src/util/com/com_guid.cpp"                        # DXGI/D3D11 COM
  "src/util/com/com_private_data.cpp"                # DXGI/D3D11 COM
  "src/util/util_gdi.cpp"                            # GDI (Windows)
  "src/util/util_luid.cpp"                           # LUID (Windows)
  "src/util/util_messagechannel.cpp"                 # okna Win32
  "src/util/util_monitor.cpp"                        # monitory Win32 (zastapione przez util_monitor_linux.cpp)
  "src/util/util_sentry.cpp"                         # Sentry (Windows)
  "src/util/util_shared_res.cpp"                     # D3D11 shared resources
  "src/util/util_window.cpp"                         # okna Win32
  "src/vulkan/vulkan_presenter.cpp"                  # WSI Win32 (zastapione przez wersje Linux)
)

# Bez naglowkow Aftermath budowana jest zaslepka util_aftermath_linux.cpp.
if [[ ! " ${DEFS[*]} " == *" -DDXVK_AFTERMATH_LINUX "* ]]; then
  EXCLUDED+=("src/util/util_aftermath.cpp" "src/util/util_aftermath_loader_linux.cpp")
fi

if [[ -n "${OPENXR_MISSING:-}" ]]; then
  EXCLUDED+=("src/dxvk/dxvk_openxr_linux.cpp")
fi

is_excluded() {
  local f="$1"
  for e in "${EXCLUDED[@]}"; do
    [[ "$f" == "$e" ]] && return 0
  done
  return 1
}

cd "$SRC"
{
  echo "# Raport natywnej kompilacji dxvk-remix"
  echo "# data: $(date -Iseconds)"
  echo
} > "$OUT/raport.txt"

JOBS="${NATIVE_BUILD_JOBS:-4}"
if ! [[ "$JOBS" =~ ^[0-9]+$ ]] || (( JOBS < 1 )); then
  echo "NATIVE_BUILD_JOBS musi byc dodatnia liczba calkowita (jest: $JOBS)" >&2
  exit 2
fi

# Stage 8: runtime id of the DXVK state cache (dxvk_state_cache.cpp, "<cache>.meta"). It changes
# when the shader set changes, so caches of another runtime build are set aside, not merged.
mkdir -p "$OUT"
_cache_id="$( { echo "dxvk-remix state cache v12"; (cd "$SHADERS" && find . -type f -name '*.h' -print0 | sort -z | xargs -0 sha256sum); } | sha256sum | cut -c1-16)"
_cache_hdr="#define RTX_STATE_CACHE_BUILD_ID \"$_cache_id\""
if [[ "$(cat "$OUT/rtx_state_cache_build_id.h" 2>/dev/null)" != "$_cache_hdr" ]]; then
  echo "$_cache_hdr" > "$OUT/rtx_state_cache_build_id.h"
fi
echo "State cache runtime id: $_cache_id"
RESULTS="$OUT/compile-results"
rm -rf "$RESULTS"
mkdir -p "$RESULTS"

source_files=()
skip=0
{
  echo "# Raport natywnej kompilacji dxvk-remix"
  echo "# data: $(date -Iseconds)"
  echo "# rownoleglosc: $JOBS"
  echo
} > "$OUT/raport.txt"

collect_dir() {
  local path="$1"
  local find_exclude="${2:-}"
  local file
  while IFS= read -r file; do
    if is_excluded "$file"; then
      skip=$((skip + 1))
      echo "SKIP $file (Windows-only)" >> "$OUT/raport.txt"
    else
      source_files+=("$file")
    fi
  done < <(if [[ -n "$find_exclude" ]]; then
    find "$path" -name "*.cpp" -not -path "$find_exclude" | sort
  else
    find "$path" -name "*.cpp" -o -name "*.c" | sort
  fi)
}

collect_dir src/util
collect_dir src/vulkan
collect_dir src/spirv
collect_dir src/dxso
collect_dir src/lssusd
collect_dir src/dxvk "*/rtx_render/*"
collect_dir src/dxvk/rtx_render

compile_one_job() {
  local idx="$1"
  local file="$2"
  local result="$RESULTS/$idx"
  local obj="$OBJ/$(echo "$file" | tr '/' '_').o"
  local errfile="$RESULTS/$idx.err"
  local compiler
  if [[ "$file" == *.c ]]; then
    compiler=(gcc -std=c11 -fPIC -O2 -w "${SAN_FLAGS[@]}" "${INC[@]}")
  elif is_port_file "$file"; then
    compiler=(g++ "${CXXFLAGS_PORT[@]}")
  else
    compiler=(g++ "${CXXFLAGS[@]}")
  fi
  if "${compiler[@]}" -c "$file" -o "$obj" 2> "$errfile"; then
    local warns; warns="$(grep -c 'warning:' "$errfile" || true)"
    if [[ "${warns:-0}" -gt 0 ]]; then
      echo "OK   $file (ostrzezenia: $warns)" > "$result"
    else
      echo "OK   $file" > "$result"
    fi
  else
    {
      echo "FAIL $file"
      sed -n '1,4p' "$errfile" | sed 's/^/     /'
    } > "$result"
  fi
}

idx=0
while (( idx < ${#source_files[@]} )); do
  compile_one_job "$idx" "${source_files[$idx]}" &
  while (( $(jobs -rp | wc -l) >= JOBS )); do
    wait -n || true
  done
  idx=$((idx + 1))
done
wait || true

ok=0
fail=0
objects=()
idx=0
while (( idx < ${#source_files[@]} )); do
  file="${source_files[$idx]}"
  result="$RESULTS/$idx"
  if [[ -f "$result" ]]; then
    cat "$result" >> "$OUT/raport.txt"
    if head -n1 "$result" | grep -q '^OK'; then
      ok=$((ok + 1))
      objects+=("$OBJ/$(echo "$file" | tr '/' '_').o")
    else
      fail=$((fail + 1))
    fi
  else
    echo "FAIL $file (brak wyniku kompilacji)" >> "$OUT/raport.txt"
    fail=$((fail + 1))
  fi
  idx=$((idx + 1))
done

{
  echo
  echo "## Podsumowanie"
  echo "skompilowane: $ok"
  echo "bledy:        $fail"
  echo "pominiete:    $skip (funkcje Windows-only)"
  # Licza sie tylko ostrzezenia wskazujace pliki portu; ostrzezenia z
  # dolaczanych naglowkow upstream (pisanych pod MSVC) sa pomijane.
  echo "ostrzezenia w kodzie portu: $(cat "$RESULTS"/*.err 2>/dev/null | grep 'warning:' | grep -cE '(_linux\.(cpp|h)|/hdremix-linux/|util_posix_|util_inotify_|_unavailable\.cpp|rtx_small_linux_backends)' || true)"
  echo "ostrzezenia z naglowkow upstream: $(cat "$RESULTS"/*.err 2>/dev/null | grep 'warning:' | grep -vcE '(_linux\.(cpp|h)|/hdremix-linux/|util_posix_|util_inotify_|_unavailable\.cpp|rtx_small_linux_backends)' || true)"
} >> "$OUT/raport.txt"

rm -f "$OUT/libdxvk_native.a"
if (( ${#objects[@]} > 0 )); then
  ar rcs "$OUT/libdxvk_native.a" "${objects[@]}"
  # libdeflate (GDEFLATE + CRC-32) dla rtx_io_gdeflate_linux.cpp.
  mkdir -p "$OUT/obj-libdeflate"
  ( cd "$OUT/obj-libdeflate" && rm -f ./*.o && ar x "$GDEFLATE_OUT/libgdeflate.a" && rm -f GDeflate*.o )
  ar rs "$OUT/libdxvk_native.a" "$OUT"/obj-libdeflate/*.o
  # sentry-native + breakpad client (hidden symbols) for util_sentry_linux.cpp.
  for lib in libsentry libbreakpad_client libunwind; do
    mkdir -p "$OUT/obj-$lib"
    ( cd "$OUT/obj-$lib" && rm -f ./*.o && ar x "$SENTRY_OUT/lib/$lib.a" && for o in *.o; do mv "$o" "${lib}__$o"; done )
    ar rs "$OUT/libdxvk_native.a" "$OUT/obj-$lib"/*.o
  done
fi

echo "Skompilowane: $ok, bledy: $fail, pominiete: $skip"
echo "Archiwum:     $OUT/libdxvk_native.a"
echo "Raport:       $OUT/raport.txt"
(( fail == 0 ))
