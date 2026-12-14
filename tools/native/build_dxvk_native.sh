#!/usr/bin/env bash
# Kompiluje natywna (linuxowa) czesc dxvk-remix: rdzen DXVK + moduly rtx_render.
#
# Skrypt nie zastepuje build systemu meson (wymaga pakietow Windows), tylko
# kompiluje zweryfikowany podzbior i zapisuje raport. Sluzy do iteracyjnego
# usuwania zaleznosci platformowych. Pliki wymagajace Windows (overlay,
# file watch, NVAPI, NGX, Reflex) sa jawnie wylaczone i odnotowane w raporcie.
set -euo pipefail

_SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
ROOT="$(cd "$_SCRIPT_DIR/../.." && pwd -P)"
SRC="$ROOT/sources/dxvk-remix"
OUT="${NATIVE_BUILD_DIR:-$ROOT/.data/native/dxvk-core}"
# NATIVE_SANITIZE=1 wlacza AddressSanitizer (diagnostyka uszkodzen pamieci).
SAN_FLAGS=()
if [[ "${NATIVE_SANITIZE:-0}" == "1" ]]; then
  SAN_FLAGS=(-fsanitize=address -fno-omit-frame-pointer -O1)
fi
OBJ="$OUT/obj"
SHADERS="$ROOT/.data/native/dxvk-shaders"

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
  -I/tmp/usdinc
  -I"$OUT"
  -I"$SHADERS"
  -I"$ROOT/.data/native/dxvk-fonts"
  -I"$ROOT/.data/native/dxvk-mdl"
)
DEFS=(-DNOMINMAX -D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR -DNDEBUG)
SIMD=(-mavx2 -mavx512f -mavx512bw -mavx512vl -msse3 -mssse3 -msse4.1 -mbmi -mbmi2 -mlzcnt -mpopcnt)
CXXFLAGS=(-std=c++17 -fPIC -O2 -g -w -Wno-changes-meaning "${SAN_FLAGS[@]}" -include "$SRC/src/util/platform/win32_compat.h" "${INC[@]}" "${DEFS[@]}" "${SIMD[@]}")

# version.h generowany przez meson.
cat > "$OUT/version.h" <<'EOF'
#pragma once
#define DXVK_VERSION "remix-main-linux-port"
EOF

EXCLUDED=(
  "src/dxvk/rtx_render/rtx_overlay_window.cpp"       # Win32 layered window
  "src/dxvk/rtx_render/rtx_visible_set_exporter.cpp" # Win32 window classes
  "src/dxvk/rtx_render/rtx_system_info.cpp"          # RtlGetVersion/Windows
  "src/dxvk/rtx_render/rtx_reflex.cpp"               # NVIDIA Reflex (NvLL)
  "src/dxvk/rtx_render/rtx_file_watch.cpp"           # ReadDirectoryChangesW (zastapione przez inotify)
  "src/dxvk/rtx_render/rtx_gpu_profile.cpp"          # NVAPI
  "src/dxvk/platform/dxvk_win32_exts.cpp"           # Win32 WSI (zastapione przez Linux offscreen)
  "src/dxvk/rtx_render/rtx_xess.cpp"                 # Intel XeSS (zastapione przez warstwe Linux)
  "src/dxvk/rtx_render/rtx_ngx_wrapper.cpp"          # NGX DLSS/NR SDK (zastapione przez warstwe Linux)
  "src/dxvk/rtx_render/rtx_remix_api.cpp"            # wymaga D3D9 swapchain
  "src/dxvk/dxvk_openvr.cpp"                         # VR (Windows)
  "src/dxvk/dxvk_openxr.cpp"                         # VR (Windows)
  "src/dxvk/hud/dxvk_hud_renderer.cpp"              # wymaga wygenerowanych czcionek
  "src/dxvk/imgui/dxvk_imgui.cpp"                    # overlay Win32 (zastapione przez dxvk_imgui_linux.cpp)
  "src/dxvk/imgui/imgui_impl_win32.cpp"              # Win32 input
  "src/dxvk/imgui/imgui_demo.cpp"                    # demo UI
  "src/dxvk/imgui/implot_demo.cpp"                   # demo UI
  "src/util/com/com_guid.cpp"                        # DXGI/D3D11 COM
  "src/util/com/com_private_data.cpp"                # DXGI/D3D11 COM
  "src/util/util_aftermath.cpp"                      # Aftermath (Windows, zastapione)
  "src/util/util_gdi.cpp"                            # GDI (Windows)
  "src/util/util_luid.cpp"                           # LUID (Windows)
  "src/util/util_messagechannel.cpp"                 # okna Win32
  "src/util/util_monitor.cpp"                        # monitory Win32 (zastapione przez util_monitor_linux.cpp)
  "src/dxvk/rtx_render/rtx_system_info.cpp"           # rejestr/Windows (zastapione przez wersje Linux)
  "src/dxvk/rtx_render/rtx_gpu_profile.cpp"           # NVAPI (zastapione przez wersje Linux)
  "src/dxvk/rtx_render/rtx_reflex.cpp"                # Reflex/NvLowLatency (zastapione)
  "src/dxvk/rtx_render/rtx_visible_set_exporter.cpp"  # komunikaty Windows (zastapione)
  "src/util/util_sentry.cpp"                         # Sentry (Windows)
  "src/util/util_shared_res.cpp"                     # D3D11 shared resources
  "src/util/util_window.cpp"                         # okna Win32
  "src/vulkan/vulkan_presenter.cpp"                  # WSI Win32 (zastapione przez wersje Linux)
)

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

ok=0
fail=0
skip=0
objects=()

compile_one() {
  local file="$1"
  local obj="$OBJ/$(echo "$file" | tr '/' '_').o"
  local compiler
  if [[ "$file" == *.c ]]; then
    compiler=(gcc -std=c11 -fPIC -O2 -w "${SAN_FLAGS[@]}" "${INC[@]}")
  else
    compiler=(g++ "${CXXFLAGS[@]}")
  fi
  if "${compiler[@]}" -c "$file" -o "$obj" 2> "$OUT/last-error.txt"; then
    ok=$((ok + 1))
    objects+=("$obj")
    echo "OK   $file" >> "$OUT/raport.txt"
  else
    fail=$((fail + 1))
    echo "FAIL $file" >> "$OUT/raport.txt"
    sed -n '1,4p' "$OUT/last-error.txt" | sed 's/^/     /' >> "$OUT/raport.txt"
  fi
}

for file in $(find src/util src/vulkan src/spirv src/dxso src/lssusd src/dxvk -name "*.cpp" -not -path "*/rtx_render/*" | sort); do
  is_excluded "$file" && { skip=$((skip + 1)); echo "SKIP $file (Windows-only)" >> "$OUT/raport.txt"; continue; }
  compile_one "$file"
done
for file in $(find src/util -name "*.c" | sort); do
  compile_one "$file"
done
for file in $(find src/dxvk/rtx_render -name "*.cpp" | sort); do
  is_excluded "$file" && { skip=$((skip + 1)); echo "SKIP $file (Windows-only)" >> "$OUT/raport.txt"; continue; }
  compile_one "$file"
done

{
  echo
  echo "## Podsumowanie"
  echo "skompilowane: $ok"
  echo "bledy:        $fail"
  echo "pominiete:    $skip (funkcje Windows-only)"
} >> "$OUT/raport.txt"

rm -f "$OUT/libdxvk_native.a"
if (( ${#objects[@]} > 0 )); then
  ar rcs "$OUT/libdxvk_native.a" "${objects[@]}"
fi

echo "Skompilowane: $ok, bledy: $fail, pominiete: $skip"
echo "Archiwum:     $OUT/libdxvk_native.a"
echo "Raport:       $OUT/raport.txt"
(( fail == 0 ))
