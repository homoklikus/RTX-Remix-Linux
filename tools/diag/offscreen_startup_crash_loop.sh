#!/usr/bin/env bash
# Start-up crash loop of the RTX Remix runtime without Omniverse Kit (stage 5, section 4).
# Starts the offscreen renderer N times per configuration (2 frames at 320x180: device
# creation, first pipeline compilations, a few frames, shutdown) and records exit codes and
# backtraces (tools/native/run_with_backtrace.sh). Configurations switch one ingredient:
#   default        as the render regression (synchronous pipeline compilation)
#   async          RTX_ENABLE_ASYNC_COMPILATION=1 (pipelines compiled on worker threads)
#   nodiskcache    __GL_SHADER_DISK_CACHE=0 (driver shader disk cache off)
#   noupscaler     no DLSS: NGX not used (rtx.upscalerType = 0)
#   onecompiler    dxvk.numCompilerThreads = 1
#   validation     Khronos validation layer incl. synchronization validation and thread safety
#   nvidiaonly     VK_DRIVER_FILES=nvidia_icd.json: only the NVIDIA ICD is loaded (no RADV,
#                  llvmpipe, Intel, nouveau driver instances in the process)
#   nopipecache    DXVK_DIAG_NO_PIPELINE_CACHE=1: pipelines created without VkPipelineCache
#   nodeferred     rtx.pipeline.useDeferredOperations = False: ray tracing pipelines compiled
#                  without VK_KHR_deferred_host_operations
#   serial         one compiler thread, no deferred operations and no NGX (all serialized)
# Usage: tools/diag/offscreen_startup_crash_loop.sh <out> <runs> [configs...]
# Runs already in results.tsv are skipped, so calling it with runs = 1, 2, 3, ... and several
# configurations interleaves the configurations (tools/diag/crash_loop_interleaved.sh).
# Env LOOP_WIDTH, LOOP_HEIGHT, LOOP_FRAMES (default 320, 180, 2).
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; RUNS="$2"; shift 2
CONFIGS=("$@"); [[ ${#CONFIGS[@]} -eq 0 ]] && CONFIGS=(default async nodiskcache noupscaler onecompiler)
BIN="${OFFSCREEN_BIN:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}"
USDLIB="$ROOT/.data/work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-1.0.3+6312fa25.lx64.r.cp312/bin"
PYPLUG="$ROOT/.data/packman/chk/kit-kernel/110.1.1+production.manylinux_2_35_x86_64.release/kernel/plugins"
mkdir -p "$OUT"
R="$OUT/results.tsv"
[[ -f "$R" ]] || printf "config\trun\trc\tseconds\tsignal_frame\tstarted\tgpu_before(temp,util,mem_mib,sm_mhz)\trss_max_kb\tvram_max_mib\tgpu_temp_max\n" > "$R"
[[ -f "$OUT/binary.sha256" ]] || sha256sum "$BIN" > "$OUT/binary.sha256"   # resumed / interleaved calls reuse it

for cfg in "${CONFIGS[@]}"; do
  envs=(RTX_ENABLE_ASYNC_COMPILATION=0); conf=()
  case "$cfg" in
    default) ;;
    async) envs=(RTX_ENABLE_ASYNC_COMPILATION=1) ;;
    nodiskcache) envs+=(__GL_SHADER_DISK_CACHE=0) ;;
    noupscaler) conf=("rtx.graphicsPreset = 4" "rtx.upscalerType = 0") ;;
    onecompiler) conf=("dxvk.numCompilerThreads = 1") ;;
    nvidiaonly) envs+=(VK_DRIVER_FILES=/usr/share/vulkan/icd.d/nvidia_icd.json) ;;
    nopipecache) envs+=(DXVK_DIAG_NO_PIPELINE_CACHE=1) ;;
    nodeferred) conf=("rtx.pipeline.useDeferredOperations = False") ;;
    serial) conf=("dxvk.numCompilerThreads = 1" "rtx.pipeline.useDeferredOperations = False"
                  "rtx.graphicsPreset = 4" "rtx.upscalerType = 0") ;;
    validation)
      envs+=(VK_LAYER_PATH="$ROOT/.data/vulkan-validation" DXVK_ENABLE_VALIDATION_LAYERS=1
             VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT
             VK_KHRONOS_VALIDATION_THREAD_SAFETY=true) ;;
    *) echo "unknown config $cfg" >&2; continue ;;
  esac
  for i in $(seq 1 "$RUNS"); do
    # Resume: a run already in the table is not repeated.
    awk -F'\t' -v c="$cfg" -v n="$i" '$1==c && $2==n {f=1} END{exit !f}' "$R" && continue
    w="$OUT/$cfg/run$i"
    mkdir -p "$w/rtx-remix/logs" "$w/rtx-remix/captures"
    cp -p "$ROOT/rtx-remix/captures/sky_gradient.dds" "$w/rtx-remix/captures/" 2>/dev/null
    : > "$w/rtx.conf"; for c in "${conf[@]}"; do echo "$c" >> "$w/rtx.conf"; done
    gpu_before=$(nvidia-smi --query-gpu=temperature.gpu,utilization.gpu,memory.used,clocks.sm --format=csv,noheader,nounits 2>/dev/null | head -1 | tr -d ' ')
    started=$(date +%s); t0=$SECONDS; rc=0
    (cd "$w" && exec env "${envs[@]}" RTX_INTEGRATE_INDIRECT_MODE=1 LD_LIBRARY_PATH="$PYPLUG:$USDLIB" \
       "$ROOT/tools/native/run_with_backtrace.sh" 180 "$w/bt" "$w/stdout.log" -- \
       "$BIN" "${LOOP_WIDTH:-320}" "${LOOP_HEIGHT:-180}" "${LOOP_FRAMES:-2}" "$w/out.png" domyslna domyslne) &
    wpid=$!; rss_max=0; vram_max=0; temp_max=0
    while kill -0 "$wpid" 2>/dev/null; do
      for p in $(pgrep -f "$w/out.png" 2>/dev/null); do
        r=$(awk '/^VmRSS:/{print $2}' "/proc/$p/status" 2>/dev/null); [[ -n "$r" && "$r" -gt "$rss_max" ]] && rss_max=$r
        v=$(nvidia-smi --query-compute-apps=pid,used_memory --format=csv,noheader,nounits 2>/dev/null | awk -F', ' -v p="$p" '$1==p {print $2}')
        [[ -n "$v" && "$v" -gt "$vram_max" ]] && vram_max=$v
      done
      t=$(nvidia-smi --query-gpu=temperature.gpu --format=csv,noheader,nounits 2>/dev/null | head -1 | tr -d ' '); t="${t%%.*}"
      [[ -n "$t" && "$t" -gt "$temp_max" ]] && temp_max=$t
      sleep 1
    done
    wait "$wpid" || rc=$?
    frame="-"
    if [[ "$rc" != 0 ]]; then
      frame=$(grep -hm1 -oE "lib[a-z_-]+\.so[.0-9]* *\+ *0x[0-9a-f]+" "$w"/bt* 2>/dev/null | tr -d ' ' | head -1)
      # systemd-coredump record of this run (any process of this binary that crashed since the start)
      sleep 3
      cpid=$(coredumpctl list --no-legend --since "@$started" 2>/dev/null | grep -F "$(basename "$BIN")" | awk '{print $5}' | tail -1)
      if [[ -n "$cpid" ]]; then
        coredumpctl info "$cpid" > "$w/core-info.txt" 2>/dev/null
        [[ "$frame" == "" || "$frame" == "-" ]] && frame=$(grep -m1 -A1 "Stack trace of thread" "$w/core-info.txt" | tail -1 | grep -oE "\(lib[^)]*\+ 0x[0-9a-f]+\)" | tr -d '() ')
      fi
      [[ -z "$frame" ]] && frame="?"
    else
      rm -rf "$w"   # keep only failed runs (and the table)
    fi
    printf "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n" "$cfg" "$i" "$rc" "$((SECONDS - t0))" "$frame" \
      "$(date -d "@$started" +%FT%T)" "$gpu_before" "$rss_max" "$vram_max" "$temp_max" >> "$R"
  done
  echo "$cfg: $(awk -F'\t' -v c="$cfg" '$1==c && $3!=0' "$R" | wc -l) failures in $RUNS"
done
