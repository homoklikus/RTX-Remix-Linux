#!/usr/bin/env bash
# Frame time and GPU memory of the RTXDI confidence fix (stage 5, section 2): the binaries
# before and after the fix are run alternately (A B A B ...) on an idle GPU, RUNS times each,
# for the configurations where RTXDI runs (NRD default preset, Ray Reconstruction).
# Usage: tools/diag/rtxdi_fix_perf.sh <out> <binary before> <binary after>
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; A="$2"; B="$3"
RUNS="${RUNS:-6}"; FRAMES="${FRAMES:-400}"; WARMUP="${WARMUP:-100}"
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
mkdir -p "$OUT"
sha256sum "$A" "$B" > "$OUT/binaries.sha256"
declare -A CONF=(
  [nrd]="rtx.graphicsPreset = 4|rtx.dlssPreset = 2|rtx.upscalerType = 0"
  [rr]="rtx.graphicsPreset = 4|rtx.dlssPreset = 2|rtx.upscalerType = 1"
)
printf "config\tbinary\trun\tmedian_ms\tp95_ms\tvram_peak_mib\n" > "$OUT/results.tsv"
for c in nrd rr; do
  IFS='|' read -ra lines <<< "${CONF[$c]}"
  for r in $(seq 1 "$RUNS"); do
    for b in before after; do
      bin="$A"; [[ $b == after ]] && bin="$B"
      d="$OUT/$c/$b/run$r"; mkdir -p "$d/rtx-remix/logs" "$d/rtx-remix/captures"
      cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$d/rtx-remix/captures/" 2>/dev/null || true
      printf "%s\n" "${lines[@]}" > "$d/rtx.conf"
      (cd "$d" && exec env RTX_ENABLE_ASYNC_COMPILATION=0 RTX_FRAME_TIME_DELTA_MS=16.667 RTX_INTEGRATE_INDIRECT_MODE=1 \
         LD_LIBRARY_PATH="$PYPLUG:$USDLIB" timeout 600 "$bin" 1280 720 "$FRAMES" "$d/out.png" domyslna domyslne \
         --warmup "$WARMUP" > "$d/stdout.log" 2>&1) &
      pid=$!; peak=0
      while kill -0 "$pid" 2>/dev/null; do
        for p in $(pgrep -P "$pid"); do
          m=$(nvidia-smi --query-compute-apps=pid,used_memory --format=csv,noheader,nounits 2>/dev/null | awk -F', ' -v p="$p" '$1==p {print $2}')
          [[ -n "$m" && "$m" -gt "$peak" ]] && peak=$m
        done
        sleep 0.5
      done
      wait "$pid"
      j=$(grep -h -o 'BENCHMARK_JSON {.*}' "$d/stdout.log")
      med=$(sed -n 's/.*"median_ms":\([0-9.]*\).*/\1/p' <<< "$j"); p95=$(sed -n 's/.*"p95_ms":\([0-9.]*\).*/\1/p' <<< "$j")
      printf "%s\t%s\t%s\t%s\t%s\t%s\n" "$c" "$b" "$r" "${med:--}" "${p95:--}" "$peak" >> "$OUT/results.tsv"
      rm -f "$d"/*.dxvk-cache
    done
  done
done
python3 - "$OUT/results.tsv" <<'PY'
import sys, statistics as st, collections
rows = [l.rstrip("\n").split("\t") for l in open(sys.argv[1])][1:]
g = collections.defaultdict(list)
for c, b, r, med, p95, vram in rows:
    if med != "-":
        g[(c, b)].append((float(med), float(p95), float(vram)))
for c in ("nrd", "rr"):
    for b in ("before", "after"):
        v = g[(c, b)]
        if v:
            print(f"{c:4s} {b:6s} n={len(v)} median_ms={st.median(x[0] for x in v):.3f} (sd {st.pstdev([x[0] for x in v]):.3f}) "
                  f"p95_ms={st.median(x[1] for x in v):.3f} vram_peak_mib={st.median(x[2] for x in v):.0f}")
PY
