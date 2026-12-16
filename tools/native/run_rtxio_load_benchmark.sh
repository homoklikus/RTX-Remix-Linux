#!/usr/bin/env bash
# RTX IO (Linux): full-package load test and benchmark on the GPU.
#
#   tools/native/run_rtxio_load_benchmark.sh
#
# Builds a package from the real NVIDIA content textures found in .data
# (lookdev HDRIs and material textures; copies, sources stay untouched), packs
# it with the native RtxIoResourcePackager (same options as the Toolkit) and,
# when Wine and the Windows packager are available, also with
# RtxIoResourcePackager.exe as a reference. Each package is loaded through
# RTX IO with GPU decompression, with forced CPU decompression, and through the
# classic loader, verified byte for byte, and damaged copies must be rejected:
#   bad/   every third blob damaged (a new file: decoded and rejected on the CPU);
#   same/  a trusted package damaged in place with its size, inode and mtime
#          kept, so only the XXH64 check of the trust cache can catch it.
# GPU decompression is used for blobs verified once on the CPU: the first load
# of a package runs on the CPU and fills the trust cache, later loads decode on
# the GPU. Shared inputs stay in .data/tmp/rtxio-bench; every run writes into
# its own .data/tmp/rtxio-bench/run-<time>/ (nothing is deleted).
set -uo pipefail
_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/native_flags.sh"
source "$_ROOT/tools/env.sh"

SRC="$_ROOT/sources/dxvk-remix"
OUT="${NATIVE_BUILD_DIR:-$_ROOT/.data/native/dxvk-core}"
USDLIB="$_ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$_ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
USDPKG="$_ROOT/.data/native/usd-plugins/usdg/usdg.so"
NGX_LIB="$SRC/submodules/dlss/lib/Linux_x86_64/libnvsdk_ngx.a"
BIN="$OUT/rtxio_load_benchmark"
TOOLS="$_ROOT/.data/native/rtxio-tools/bin"
WORK="$RTX_REMIX_DATA_DIR/tmp/rtxio-bench"
RUN="${RTX_TEST_RUN_DIR:+$RTX_TEST_RUN_DIR/rtxio-load}"; RUN="${RUN:-$WORK/run-$(date +%Y%m%d-%H%M%S)}"
mkdir -p "$WORK" "$RUN"
echo "== Results: $RUN"

INC=(
  -I"$SRC/src" -I"$SRC/src/d3d9" -I"$SRC/src/lssusd" -I"$SRC/src/util"
  -I"$SRC/src/dxvk" -I"$SRC/src/dxvk/rtx_render" -I"$SRC/src/dxvk/shaders"
  -I"$SRC/src/usd-plugins/usdg/include"
  -I"$SRC/include" -I"$SRC/include/platform" -I"$SRC/public/include"
  -I"$SRC/submodules" -I"$SRC/submodules/rtxdi/rtxdi-sdk/include"
  -I"$SRC/submodules/dlss/include" -I"$SRC/submodules/nrc/Include"
  -I"$SRC/submodules/nvapi" -I"$SRC/src/tracy"
  -I"$_ROOT/.data/src/OpenUSD-25.11" -I"$_ROOT/.data/src/oneTBB-2021.13.0/include"
  -I"$_ROOT/sources/nrd/Include" -I"$USD_CONFIG_INC"
  -I"$OUT" -I"$_ROOT/.data/native/dxvk-shaders" -I"$_ROOT/.data/native/dxvk-fonts"
  -I"$_ROOT/.data/native/dxvk-mdl"
)
EXTRA_DEFS=()
if [[ -f "$_ROOT/.data/deps/aftermath-headers/include/GFSDK_Aftermath_GpuCrashDump.h" ]]; then
  INC+=(-I"$_ROOT/.data/deps/aftermath-headers/include"); EXTRA_DEFS+=(-DDXVK_AFTERMATH_LINUX)
fi
# Same defines as the archive (build_dxvk_native.sh): RtxIo's layout depends on them.
CXXFLAGS=(-std=c++17 -fPIC -O2 -g -DNDEBUG -DNOMINMAX -D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR
  -DWITH_GDEFLATE_CPU -DWITH_RTXIO "${EXTRA_DEFS[@]}" -w -Wno-changes-meaning "${NATIVE_ARCH_FLAGS[@]}"
  -include "$SRC/src/util/platform/win32_compat.h" "${INC[@]}")
mapfile -t USD_ARR < <(ls "$USDLIB"/libusd_*.so)

echo "== Build: $BIN"
g++ "${CXXFLAGS[@]}" "$_ROOT/tools/native/tests/rtxio_load_benchmark.cpp" \
  "$OUT/libdxvk_native.a" "$NGX_LIB" -o "$BIN" \
  "${USD_ARR[@]}" "$USDPKG" -Wl,-rpath,"$(native_rel_rpath "$(dirname "$BIN")" "$(dirname "$USDPKG")")" -L"$USDLIB" -ltbb -L"$PYPLUG" -lpython3.12 \
  -Wl,-rpath,"$(native_rel_rpath "$(dirname "$BIN")" "$USDLIB"):$(native_rel_rpath "$(dirname "$BIN")" "$PYPLUG")" \
  -lpthread -ldl -lvulkan -lz || exit 1
"$_ROOT/tools/native/install_ai_runtime_libs.sh" "$OUT" >/dev/null 2>&1 || true

echo "== Package from content textures"
if [[ ! -f "$WORK/lin/mod.pkg" ]]; then
  [[ -e "$WORK/in" ]] && { echo "$WORK/in exists without a package; move it away first"; exit 1; }
  mkdir -p "$WORK/in/textures"
  n=0
  while IFS= read -r f; do
    n=$((n + 1)); cp "$f" "$WORK/in/textures/$(printf '%03d' $n)_$(basename "$f")"
  done < <(find "$RTX_REMIX_DATA_DIR/win-install" "$RTX_REMIX_DATA_DIR/tmp/remaster" -name '*.dds' -size +200k 2>/dev/null | sort)
  head -c 3000000 /dev/urandom > "$WORK/in/textures/zz_mesh_data.bin"
  find "$WORK/in" -type f | sort > "$WORK/list.txt"
  mkdir -p "$WORK/lin"
  "$TOOLS/RtxIoResourcePackager" -l "$WORK/list.txt" -o "$WORK/lin/mod.pkg" -b "$WORK/in" -c 12 -v -m 8 > "$WORK/linpack.log" 2>&1 || { echo "packager failed"; exit 1; }
fi
echo "   $(wc -l < "$WORK/list.txt") files, $(du -sh "$WORK/in" | cut -f1) source, package $(du -h "$WORK/lin/mod.pkg" | cut -f1)"

WINBIN="$_ROOT/.data/win-install/kit/../exts/lightspeed.trex.rtxio.core/deps/rtxio/bin"
WINPKG=""
if command -v wine >/dev/null; then
  WINEXE="$(find "$RTX_REMIX_DATA_DIR/win-install" -name RtxIoResourcePackager.exe 2>/dev/null | head -1)"
  if [[ -n "$WINEXE" ]]; then
    if [[ ! -f "$WORK/win/mod.pkg" ]]; then
      mkdir -p "$WORK/win"
      sed 's|^|Z:|; s|/|\\|g' "$WORK/list.txt" > "$WORK/list-win.txt"
      w() { echo "Z:$1" | sed 's|/|\\|g'; }
      ( cd "$(dirname "$WINEXE")" && WINEDEBUG=-all wine RtxIoResourcePackager.exe -l "$(w "$WORK/list-win.txt")" \
          -o "$(w "$WORK/win/mod.pkg")" -b "$(w "$WORK/in")" -c 12 -v -m 8 ) > "$WORK/winpack.log" 2>&1
    fi
    [[ -f "$WORK/win/mod.pkg" ]] && WINPKG="$WORK/win"
  fi
fi

DAMAGE='
import os, struct, sys
path, out = sys.argv[1], sys.argv[2]
d = bytearray(open(path, "rb").read())
_, _, dic = struct.unpack_from("<IIQ", d, 0)
nres, nblob = struct.unpack_from("<HH", d, dic)
o = dic + 4 + 20 * nres
for i in range(0, nblob, 3):  # every third blob: damaged tile data, tile tables intact
    q, size, _ = struct.unpack_from("<QII", d, o + 16 * i)
    off = q & ((1 << 40) - 1)
    for k in range(off + 8 + size // 2, off + size, max(1, size // 16)):
        d[k] ^= 0xA5
if out == path:  # in place: keep inode, size and modification time
    st = os.stat(path)
    with open(path, "r+b") as f:
        f.write(d)
    os.utime(path, ns=(st.st_atime_ns, st.st_mtime_ns))
else:
    open(out, "wb").write(d)
'
mkdir -p "$RUN/bad" "$RUN/same"
python3 -c "$DAMAGE" "$WORK/lin/mod.pkg" "$RUN/bad/mod.pkg"
cp --preserve=timestamps "$WORK/lin/mod.pkg" "$RUN/same/mod.pkg"

rc=0
show() { grep -E "^RTX IO:|^run [0-9]|^assets|^RTX IO requests|^first load|^damaged|^RESULT|^FAIL" "$1"; }
run() { # name pkgdir damageddir [env...]
  local name="$1" pkg="$2" bad="$3"; shift 3
  echo "== $name"
  local damaged=(); [[ -n "$bad" ]] && damaged=("$bad")
  env DXVK_USE_RTXIO=1 DXVK_RTXIO_TRUST_CACHE="$RUN/trust.bin" "$@" "$BIN" "$pkg" "$WORK/in" "${damaged[@]}" > "$RUN/$name.log" 2>&1
  local r=$?
  show "$RUN/$name.log"
  [[ $r -eq 0 ]] || { echo "   exit code $r"; rc=1; }
}
# 1. Linux package: first load on the CPU (fills the trust cache), then GPU.
run gpu-linux-pkg "$WORK/lin" "$RUN/bad"
# 2. Forced CPU decoding (fallback path).
run cpu-linux-pkg "$WORK/lin" "$RUN/bad" DXVK_RTXIO_FORCE_CPU_DECODING=1
# 3. Same package again in a new process: trusted from the first load (GPU from the first run).
run gpu-linux-pkg-trusted "$WORK/lin" ""
# 4. GPU output also checked against the CRC-32.
run gpu-linux-pkg-verify "$WORK/lin" "" DXVK_RTXIO_VERIFY_GPU_DECODING=1
# 5. In-place damage of a trusted package (same file identity).
run same-trust "$RUN/same" "" RTXIO_BENCH_REPEAT=1
python3 -c "$DAMAGE" "$RUN/same/mod.pkg" "$RUN/same/mod.pkg"
run same-damaged-in-place "$WORK/lin" "$RUN/same" RTXIO_BENCH_REPEAT=1
if [[ -n "$WINPKG" ]]; then
  cmp -s "$WORK/lin/mod.pkg" "$WORK/win/mod.pkg" && echo "   Linux package == Windows package (bytes)" || echo "   Linux and Windows packages differ in bytes"
  run gpu-windows-pkg "$WINPKG" ""
else
  echo "SKIP Windows-packed reference (no Wine or RtxIoResourcePackager.exe)"
fi
exit $rc
