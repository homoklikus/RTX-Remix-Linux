#!/usr/bin/env bash
# Memory growth of repeated device lifecycles (stage 5): which memory grows and which subsystem
# causes it. Every configuration runs runtime_lifecycle_tests --scenario cycles in a new process
# with LIFECYCLE_MEMORY_DETAIL=1 (smaps classes, mallinfo2, mappings every 10 cycles) and
# samples the process GPU memory (nvidia-smi) every 2 s.
# Usage: tools/diag/lifecycle_memory.sh <out> [config:cycles ...]
#   configs: base nocontext validation trim noprewarm noopenxr nodenoiser
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; shift
RUNS=("$@"); [[ ${#RUNS[@]} -eq 0 ]] && RUNS=(base:100 nocontext:100 trim:100 noprewarm:100 noopenxr:100 nodenoiser:100 validation:100 base:300 base:1000)
BIN="$ROOT/.data/native/dxvk-core/runtime_lifecycle_tests"
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
mkdir -p "$OUT"
sha256sum "$BIN" > "$OUT/binary.sha256"
for spec in "${RUNS[@]}"; do
  cfg="${spec%%:*}"; cycles="${spec##*:}"
  w="$OUT/$cfg-$cycles"; mkdir -p "$w/rtx-remix/logs"
  envs=(LD_LIBRARY_PATH="$PYPLUG:$USDLIB" LIFECYCLE_MEMORY_DETAIL=1 RTX_OPENXR=0)
  args=(--scenario cycles --cycles "$cycles" --with-context --rss-limit-kb 0)
  : > "$w/rtx.conf"
  case "$cfg" in
    base) ;;
    nocontext) args=(--scenario cycles --cycles "$cycles" --no-context --rss-limit-kb 0) ;;
    trim) envs+=(LIFECYCLE_MALLOC_TRIM=1) ;;
    noprewarm) envs+=(RTX_ASYNC_SHADER_PREWARMING=0) ;;
    noopenxr) envs+=(RTX_OPENXR=0) ;;          # same as base (OpenXR off in every run); kept for the table
    withopenxr) envs=("${envs[@]/RTX_OPENXR=0/RTX_OPENXR=1}") ;;
    nodenoiser) echo "rtx.useDenoiser = False" >> "$w/rtx.conf" ;;
    validation) envs+=(VK_LAYER_PATH="$ROOT/.data/vulkan-validation" DXVK_ENABLE_VALIDATION_LAYERS=1) ;;
    nopipecache) envs+=(DXVK_DIAG_NO_PIPELINE_CACHE=1) ;;
    nodeferred) echo "rtx.pipeline.useDeferredOperations = False" >> "$w/rtx.conf" ;;
    onecompiler) echo "dxvk.numCompilerThreads = 1" >> "$w/rtx.conf" ;;
    *) echo "unknown config $cfg"; continue ;;
  esac
  (cd "$w" && exec env "${envs[@]}" "$BIN" "${args[@]}" > "$w/out.log" 2>&1) &
  pid=$!
  : > "$w/vram.tsv"
  while kill -0 "$pid" 2>/dev/null; do
    for p in $(pgrep -P "$pid") "$pid"; do
      m=$(nvidia-smi --query-compute-apps=pid,used_memory --format=csv,noheader,nounits 2>/dev/null | awk -F', ' -v p="$p" '$1==p {print $2}')
      [[ -n "$m" ]] && printf "%s\t%s\n" "$(date +%s)" "$m" >> "$w/vram.tsv"
    done
    sleep 2
  done
  wait "$pid"; rc=$?
  echo "$cfg cycles=$cycles rc=$rc $(grep -h SUMMARY "$w/out.log" | grep -o 'rss_baseline_kb=[0-9]* .*rss_growth_kb=[0-9]*' | head -1)"
done
python3 - "$OUT" <<'PY'
import glob, os, re, sys
out = sys.argv[1]
for d in sorted(glob.glob(os.path.join(out, "*-*"))):
    log = os.path.join(d, "out.log")
    if not os.path.exists(log): continue
    mem = [l for l in open(log, errors="replace") if l.startswith("MEMORY ")]
    if len(mem) < 3: continue
    def parse(l): return {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", l)}
    base, first, last = parse(mem[0]), parse(mem[1]), parse(mem[-1])
    n = last["cycle"] - first["cycle"]
    keys = sorted(k for k in last if k.endswith("_kb") or k == "mappings")
    print(f"== {os.path.basename(d)}: per cycle from cycle {first['cycle']} to {last['cycle']} ({n} cycles), total from baseline")
    for k in keys:
        if k in first and k in base:
            per = (last[k] - first[k]) / n if n else 0
            if abs(per) >= 1 or abs(last[k] - base[k]) >= 1024:
                print(f"   {k:30s} per_cycle {per:9.1f}   total {last[k] - base[k]:9d}")
    trims = [l for l in open(log, errors="replace") if l.startswith("TRIM ")]
    if trims:
        t = parse(trims[-1]); print(f"   malloc_trim at end: rss {t['rss_before_kb']} -> {t['rss_after_kb']} kB")
    v = [int(l.split()[1]) for l in open(os.path.join(d, "vram.tsv")) if l.strip()] if os.path.exists(os.path.join(d, "vram.tsv")) else []
    if v: print(f"   GPU memory (nvidia-smi): first {v[0]} MiB, max {max(v)} MiB, last {v[-1]} MiB, samples {len(v)}")
PY
