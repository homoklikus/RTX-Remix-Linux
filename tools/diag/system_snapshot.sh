#!/usr/bin/env bash
# Records the state that can influence rendering, before and after a reboot:
# SHA-256 of the frozen binaries, every shared library and data file the renderer
# opened (from an strace list), the shader headers and runtime data; Vulkan,
# driver, GPU, kernel and process configuration.
# Usage: tools/diag/system_snapshot.sh <output dir> <frozen dir> [strace file list]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; FROZEN="$2"; FILES="${3:-}"
mkdir -p "$OUT"
{
  sha256sum "$FROZEN"/bin/*
  if [[ -n "$FILES" && -f "$FILES" ]]; then
    grep -vE '^/(proc|sys|dev|tmp)/|/work-run-|test-runs|ComputeCache|GLCache|\.sentry-native' "$FILES" |
      while read -r f; do [[ -f "$f" ]] && sha256sum "$f"; done
  fi
} > "$OUT/sha256-binaries-libraries-data.txt" 2>/dev/null
( cd "$ROOT/.data/native" && find dxvk-shaders dxvk-fonts dxvk-mdl -type f -print0 2>/dev/null |
    sort -z | xargs -0 sha256sum ) > "$OUT/sha256-shaders.txt" 2>/dev/null
( cd "$ROOT/.data/native/dxvk-core" && sha256sum *.so* nrc_linux/* 2>/dev/null ) > "$OUT/sha256-runtime-libs.txt"
sha256sum "$ROOT/rtx-remix/captures/sky_gradient.dds" "$ROOT"/.data/native/reference-stage3/*.png > "$OUT/sha256-inputs-references.txt"

vulkaninfo --summary > "$OUT/vulkaninfo-summary.txt" 2>&1
vulkaninfo > "$OUT/vulkaninfo-full.txt" 2>&1
vulkaninfo --json -o "$OUT/vulkaninfo.json" > /dev/null 2>&1 || true
nvidia-smi -q > "$OUT/nvidia-smi-q.txt" 2>&1
nvidia-smi -q -d CLOCK,PERFORMANCE,POWER,TEMPERATURE,ECC,PAGE_RETIREMENT,ROW_REMAPPER > "$OUT/nvidia-smi-clocks.txt" 2>&1
cat /proc/driver/nvidia/version /proc/driver/nvidia/params > "$OUT/nvidia-driver-params.txt" 2>&1
cat /proc/driver/nvidia/gpus/*/information > "$OUT/nvidia-gpu-information.txt" 2>&1
lspci -vv -s "$(lspci | awk '/NVIDIA/ && /VGA/ {print $1; exit}')" > "$OUT/lspci-gpu.txt" 2>&1
{ uname -a; cat /proc/cmdline; echo; journalctl --list-boots --no-pager | tail -3; echo;
  sysctl kernel.randomize_va_space vm.overcommit_memory vm.max_map_count 2>/dev/null; ulimit -a; } > "$OUT/system.txt" 2>&1
{ grep -m1 "model name" /proc/cpuinfo; grep -m1 microcode /proc/cpuinfo; grep -m1 "^flags" /proc/cpuinfo; } > "$OUT/cpu.txt"
journalctl -k -b --no-pager 2>/dev/null | grep -iE "nvidia|nvrm|microcode|BAR|resizable" | head -200 > "$OUT/kernel-log.txt"
env | grep -vE "TOKEN|SECRET|PASSWORD|KEY|COOKIE" | sort > "$OUT/environment.txt"
ldd "$FROZEN"/bin/* > "$OUT/ldd.txt" 2>&1
dpkg -l | awk '/^ii/ {print $2, $3}' > "$OUT/packages.txt"
ls -la --time-style=full-iso /usr/share/vulkan/icd.d /usr/share/vulkan/implicit_layer.d /etc/vulkan > "$OUT/vulkan-layers.txt" 2>&1
echo "SNAPSHOT_DONE $OUT"
