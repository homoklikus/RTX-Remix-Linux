#!/usr/bin/env bash
# RTX IO with packages built by the Toolkit from a real project, plus 4K and 8K
# material sets; GPU and CPU decompression, cold and warm page cache, VRAM.
#
#   tools/tests/run_rtxio_project_test.sh [out dir]
#
# Inputs (copies; the project and its sources are not modified):
#   project/ copy of the remaster project's mod (.data/tmp/remaster/.../MyRemaster)
#   4k/, 8k/ the project's bricks material (albedo BC7 sRGB, normal BC5,
#            roughness and height BC4, full mip chains) scaled to 4096^2 / 8192^2
#            with rtx_texconv, so the texel content is real, only enlarged.
# Each directory is packed by the Toolkit (RtxIoCore.compress_directory, the
# Toolkit's RTX IO packaging path) and loaded by tools/native/tests/
# rtxio_load_benchmark.cpp (byte-for-byte verification of every asset):
#   cold-cpu   page cache of the package evicted (posix_fadvise DONTNEED, no root
#              needed), fresh trust cache -> CPU decode, fills the trust cache;
#   cold-gpu   page cache evicted again, trust cache warm -> GPU decode;
#   warm-gpu   package in the page cache, trust cache warm -> GPU decode;
#   warm-cpu   forced CPU decode (DXVK_RTXIO_FORCE_CPU_DECODING=1);
#   damaged    a damaged copy (every third blob) must be rejected.
# Peak GPU memory of the process is sampled with nvidia-smi every 50 ms.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$ROOT/tools/env.sh"
OUT="${1:-${RTX_TEST_RUN_DIR:+$RTX_TEST_RUN_DIR/rtxio-project}}"
OUT="${OUT:-$RTX_REMIX_DATA_DIR/tmp/rtxio-project/run-$(date +%Y%m%d-%H%M%S)}"
mkdir -p "$OUT"
BIN="$RTX_REMIX_DATA_DIR/native/dxvk-core/rtxio_load_benchmark"
TEXCONV="$RTX_REMIX_DATA_DIR/native/hdremix/rtx_texconv"
MOD="$RTX_REMIX_DATA_DIR/tmp/remaster/game/rtx-remix/mods/MyRemaster"
[[ -x "$BIN" ]] || "$ROOT/tools/native/run_rtxio_load_benchmark.sh" > "$OUT/build-benchmark.log" 2>&1
[[ -x "$BIN" && -x "$TEXCONV" && -d "$MOD" ]] || { echo "FAIL: benchmark, rtx_texconv or project missing"; exit 1; }

echo "== Inputs"
cp -a "$MOD" "$OUT/project"
for size in 4096 8192; do
  d="$OUT/$([[ $size == 4096 ]] && echo 4k || echo 8k)/textures"
  png="$OUT/png-$size"   # intermediate PNGs, outside the packed directory
  mkdir -p "$d" "$png"
  python3 - "$MOD/assets/bricks" "$png" "$size" <<'PY'
import sys
from PIL import Image
src, dst, size = sys.argv[1], sys.argv[2], int(sys.argv[3])
for name in ("albedo", "normal_ogl", "roughness", "height"):
    im = Image.open(f"{src}/{name}.png")
    im = im.convert("RGBA" if name in ("albedo", "normal_ogl") else "L")
    im.resize((size, size), Image.LANCZOS).save(f"{dst}/{name}_{size}.png")
PY
  "$TEXCONV" "$png/albedo_$size.png" -f bc7 --srgb -o "$d/albedo_$size.dds" > /dev/null
  "$TEXCONV" "$png/normal_ogl_$size.png" -f bc5 --normal -o "$d/normal_ogl_$size.dds" > /dev/null
  "$TEXCONV" "$png/roughness_$size.png" -f bc4 --linear -o "$d/roughness_$size.dds" > /dev/null
  "$TEXCONV" "$png/height_$size.png" -f bc4 --linear -o "$d/height_$size.dds" > /dev/null
done
for c in project 4k 8k; do
  echo "   $c: $(find "$OUT/$c" -name '*.dds' | wc -l) DDS, $(du -sh --apparent-size "$OUT/$c" | cut -f1)"
done

echo "== Toolkit packaging (RtxIoCore.compress_directory)"
RTXIO_PACKAGE_DIRS="$OUT/project:$OUT/4k:$OUT/8k" timeout -k 10 900 "$ROOT/tools/run-toolkit.sh" --headless --no-window \
  --exec "\"$ROOT/tools/tests/rtxio_project_package.py\"" > "$OUT/toolkit-package.log" 2>&1
grep "^RTXIO_PACKAGE" "$OUT/toolkit-package.log" | sed 's/^/   /'
grep -q "^RTXIO_PACKAGE_DONE OK" "$OUT/toolkit-package.log" || { echo "FAIL: Toolkit packaging"; exit 1; }
# The packages are loaded from their own directory: next to the loose .dds files
# the loader would find the uncompressed sources first (they stay the reference
# for the byte-for-byte check).
for c in project 4k 8k; do
  mkdir -p "$OUT/$c-pkg"
  cp -p "$OUT/$c"/*.pkg "$OUT/$c-pkg/"
done

DAMAGE='
import struct, sys
path, out = sys.argv[1], sys.argv[2]
d = bytearray(open(path, "rb").read())
_, _, dic = struct.unpack_from("<IIQ", d, 0)
nres, nblob = struct.unpack_from("<HH", d, dic)
o = dic + 4 + 20 * nres
for i in range(0, nblob, 3):
    q, size, _ = struct.unpack_from("<QII", d, o + 16 * i)
    off = q & ((1 << 40) - 1)
    for k in range(off + 8 + size // 2, off + size, max(1, size // 16)):
        d[k] ^= 0xA5
open(out, "wb").write(d)
'
evict() { # drop the page cache of every package below $1 (own files, no privileges)
  python3 - "$1" <<'PY'
import os, sys, pathlib
for p in pathlib.Path(sys.argv[1]).rglob("*.pkg"):
    fd = os.open(p, os.O_RDONLY)
    os.posix_fadvise(fd, 0, 0, os.POSIX_FADV_DONTNEED)
    os.close(fd)
PY
}
resident() { # percentage of the package pages in the page cache
  python3 - "$1" <<'PY'
import mmap, os, sys, pathlib, ctypes
libc = ctypes.CDLL("libc.so.6", use_errno=True)
tot = res = 0
for p in pathlib.Path(sys.argv[1]).rglob("*.pkg"):
    size = p.stat().st_size
    with open(p, "rb") as f:
        # ACCESS_COPY: private mapping, addressable by ctypes; nothing is written to the file
        m = mmap.mmap(f.fileno(), size, access=mmap.ACCESS_COPY)
        buf = ctypes.c_char.from_buffer(m)
        pages = (size + mmap.PAGESIZE - 1) // mmap.PAGESIZE
        vec = (ctypes.c_ubyte * pages)()
        libc.mincore(ctypes.c_void_p(ctypes.addressof(buf)), ctypes.c_size_t(size), vec)
        res += sum(v & 1 for v in vec); tot += pages
        del buf
        m.close()
print(f"{100.0 * res / max(tot, 1):.0f}")
PY
}
rc=0
run() { # case name env...
  local c="$1" name="$2"; shift 2
  local log="$OUT/$c-$name.log" vram="$OUT/$c-$name.vram"
  local before; before="$(resident "$OUT/$c-pkg")"
  env DXVK_USE_RTXIO=1 DXVK_RTXIO_TRUST_CACHE="$OUT/$c-trust.bin" RTXIO_BENCH_REPEAT=1 "$@" \
    "$BIN" "$OUT/$c-pkg" "$OUT/$c" ${DAMAGED:+"$DAMAGED"} > "$log" 2>&1 &
  local pid=$! peak=0
  while kill -0 $pid 2>/dev/null; do
    local m; m="$(nvidia-smi --query-compute-apps=pid,used_memory --format=csv,noheader,nounits 2>/dev/null | awk -F', ' -v p=$pid '$1==p{print $2}')"
    [[ -n "$m" && "$m" -gt "$peak" ]] && peak=$m
    sleep 0.05
  done
  wait $pid; local r=$?
  echo "$peak" > "$vram"
  local res; res="$(grep -E '^RESULT' "$log" | tail -1)"
  printf '   %-8s %-9s cache %3s%% resident | %s | %s | %s | peak VRAM %s MiB\n' "$c" "$name" "$before" \
    "$(grep -E '^assets' "$log" | sed 's/; classic.*//')" "$(grep -E '^RTX IO requests' "$log" | sed 's/RTX IO requests/requests/')" "${res:-no RESULT}" "$peak"
  [[ $r -eq 0 && "$res" == "RESULT OK" ]] || { echo "   FAIL ($c $name, exit $r)"; rc=1; }
  # Every load must really decode package blobs (GPU or CPU), not read loose files.
  if [[ "$name" != damaged ]] && grep -qE "^RTX IO requests [0-9]+ \(GPU 0, CPU 0," "$log"; then
    echo "   FAIL ($c $name): no compressed blob was decoded"; rc=1
  fi
}
for c in project 4k 8k; do
  echo "== $c"
  # Trust cache file of this run and case: absent at first, so the first load is cold.
  evict "$OUT/$c-pkg"; run "$c" cold-cpu
  evict "$OUT/$c-pkg"; run "$c" cold-gpu
  run "$c" warm-gpu
  run "$c" warm-cpu DXVK_RTXIO_FORCE_CPU_DECODING=1
  mkdir -p "$OUT/$c-damaged"
  for p in "$OUT/$c"/*.pkg; do python3 -c "$DAMAGE" "$p" "$OUT/$c-damaged/$(basename "$p")"; done
  DAMAGED="$OUT/$c-damaged" run "$c" damaged
  grep -E "^damaged" "$OUT/$c-damaged.log" | sed 's/^/     /'
done
exit $rc
