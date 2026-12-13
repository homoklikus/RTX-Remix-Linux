#!/usr/bin/env bash
# Kompiluje natywna (linuxowa) czesc rdzenia dxvk-remix.
#
# Skrypt nie zastepuje pelnego build systemu meson (ten wymaga pakietow
# Packman dla Windows). Kompiluje zweryfikowany podzbior modulow, ktore nie
# zaleza od naglowkow D3D9/Win32, i zapisuje raport z wynikami. Sluzy do
# iteracyjnego usuwania zaleznosci platformowych i wykrywania regresji.
#
# Wynik: .data/native/dxvk-core/libdxvk_native_core.a oraz
#        .data/native/dxvk-core/raport.txt
set -euo pipefail

_SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
ROOT="$(cd "$_SCRIPT_DIR/../.." && pwd -P)"
SRC="$ROOT/sources/dxvk-remix"
OUT="$ROOT/.data/native/dxvk-core"
OBJ="$OUT/obj"

mkdir -p "$OBJ"

INC=(
  -I"$SRC/src"
  -I"$SRC/src/util"
  -I"$SRC/src/dxvk"
  -I"$SRC/src/dxvk/rtx_render"
  -I"$SRC/src/dxvk/shaders"
  -I"$SRC/src/d3d9"
  -I"$SRC/include"
  -I"$SRC/include/platform"
  -I"$SRC/submodules"
  -I"$SRC/submodules/rtxdi/rtxdi-sdk/include"
  -I"$ROOT/.data/src/OpenUSD-25.11"
  -I"$ROOT/.data/src/oneTBB-2021.13.0/include"
  -I/tmp/usdinc
)
DEFS=(-DNOMINMAX -D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR)
# SIMD: kod util_fastops ma sciezki AVX2/AVX512 wybierane w czasie wykonania.
SIMD=(-mavx2 -mavx512f -mavx512bw -mavx512vl -msse4.1 -mbmi -mbmi2 -mlzcnt -mpopcnt)
CXXFLAGS=(-std=c++17 -fPIC -O2 -w "${INC[@]}" "${DEFS[@]}" "${SIMD[@]}")

# version.h jest generowany przez meson; tworzymy go lokalnie.
cat > "$OUT/version.h" <<'EOF'
#pragma once
#define DXVK_VERSION "remix-main-linux-port"
EOF
INC+=(-I"$OUT")

SOURCES=(
  src/util/util_string.cpp
  src/util/util_filesys.cpp
  src/util/util_matrix.cpp
  src/util/util_fastops.cpp
  src/util/util_fps_limiter.cpp
  src/util/util_local_data.cpp
  src/util/config/config.cpp
  src/util/log/log.cpp
  src/util/log/log_debug.cpp
  src/util/log/metrics.cpp
  src/util/thread.cpp
  src/util/platform/util_env_linux.cpp
  src/util/sha1/sha1.c
  src/util/sha1/sha1_util.cpp
  src/vulkan/vulkan_loader.cpp
  src/vulkan/vulkan_names.cpp
  src/dxvk/dxvk_extensions.cpp
  src/dxvk/dxvk_format.cpp
  src/dxvk/dxvk_util.cpp
  src/dxvk/dxvk_resource.cpp
  src/dxvk/dxvk_signal.cpp
  src/dxvk/dxvk_lifetime.cpp
  src/dxvk/dxvk_barrier.cpp
)

# Pliki, ktore nadal wymagaja naglowkow D3D9/Win32. Utrzymywane na liscie,
# aby pokazywac postep portu (raport).
PENDING=(
  src/dxvk/dxvk_device.cpp
  src/dxvk/dxvk_memory.cpp
  src/dxvk/dxvk_buffer.cpp
  src/dxvk/dxvk_image.cpp
  src/dxvk/dxvk_sampler.cpp
  src/dxvk/dxvk_gpu_event.cpp
  src/dxvk/dxvk_gpu_query.cpp
  src/dxvk/rtx_render/rtx_renderer.cpp
  src/dxvk/rtx_render/rtx_scene_manager.cpp
  src/vulkan/vulkan_presenter.cpp
)

cd "$SRC"
ok=0
fail=0
objects=()
{
  echo "# Raport natywnej kompilacji dxvk-remix"
  echo "# data: $(date -Iseconds)"
  echo
  echo "## Moduly skompilowane"
} > "$OUT/raport.txt"

for file in "${SOURCES[@]}"; do
  obj="$OBJ/$(echo "$file" | tr '/' '_').o"
  if [[ "$file" == *.c ]]; then
    compiler=(gcc -std=c11 -fPIC -O2 -w "${INC[@]}")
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
    sed -n '1,6p' "$OUT/last-error.txt" | sed 's/^/     /' >> "$OUT/raport.txt"
  fi
done

{
  echo
  echo "## Moduly oczekujace (D3D9/Win32)"
  for file in "${PENDING[@]}"; do
    echo "TODO $file"
  done
  echo
  echo "## Podsumowanie"
  echo "skompilowane: $ok"
  echo "bledy:        $fail"
} >> "$OUT/raport.txt"

if (( ${#objects[@]} > 0 )); then
  ar rcs "$OUT/libdxvk_native_core.a" "${objects[@]}"
fi

echo "Skompilowane: $ok, bledy: $fail"
echo "Biblioteka:   $OUT/libdxvk_native_core.a"
echo "Raport:       $OUT/raport.txt"
if (( fail > 0 )); then
  exit 1
fi
