#!/usr/bin/env bash
# Runs rt_pipeline_leak_repro (plain Vulkan, no DXVK/Remix) in several variants and summarises heap
# growth per cycle after warmup. Usage: rt_leak_repro_study.sh <out dir> <cycles> [variant...]
# Variants: base keep1 thr1 cache deferred (default: all).
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${1:?out dir}"; CYC="${2:?cycles}"; shift 2
VARIANTS=("$@"); [ ${#VARIANTS[@]} -eq 0 ] && VARIANTS=(base keep1 thr1 cache deferred)
BIN="$ROOT/.data/native/tests/rt_pipeline_leak_repro"
RECIPE="$ROOT/.data/diag/rt-leak-repro-20261218/recipe"
mkdir -p "$OUT"
nvidia-smi --query-gpu=driver_version,name --format=csv,noheader > "$OUT/driver.txt"
sha256sum "$BIN" > "$OUT/binary.sha256"
for v in "${VARIANTS[@]}"; do
  case "$v" in
    base) args=(--threads 4) ;;
    keep1) args=(--threads 4 --keep-device) ;;
    thr1) args=(--threads 1) ;;
    cache) args=(--threads 4 --cache) ;;
    deferred) args=(--threads 4 --deferred) ;;
    *) echo "unknown variant $v"; continue ;;
  esac
  "$BIN" --recipe "$RECIPE" --cycles "$CYC" "${args[@]}" > "$OUT/$v.tsv" 2> "$OUT/$v.err"
  echo "$v rc=$?" >> "$OUT/rc.txt"
done
python3 - "$OUT" "$CYC" "${VARIANTS[@]}" > "$OUT/SUMMARY.txt" <<'EOF'
import sys
out, cyc, vs = sys.argv[1], int(sys.argv[2]), sys.argv[3:]
warm = min(20, cyc // 5)
print(f"variant  cycles  heap@{warm}  heap@end  heap_kB_per_cycle  rss@{warm}  rss@end  rss_kB_per_cycle")
for v in vs:
    rows = []
    try:
        for l in open(f"{out}/{v}.tsv"):
            p = l.split()
            if len(p) == 3 and p[0].isdigit():
                rows.append(tuple(map(int, p)))
    except OSError:
        pass
    if len(rows) <= warm + 1:
        print(f"{v}: incomplete ({len(rows)} rows)"); continue
    a, b = rows[warm], rows[-1]
    n = b[0] - a[0]
    print(f"{v:8} {b[0]:6} {a[1]:9} {b[1]:9} {(b[1]-a[1])/n:17.1f} {a[2]:8} {b[2]:8} {(b[2]-a[2])/n:16.1f}")
EOF
cat "$OUT/SUMMARY.txt"
