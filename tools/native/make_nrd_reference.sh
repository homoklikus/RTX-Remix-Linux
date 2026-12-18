#!/usr/bin/env bash
# Versioned statistical reference set for the NRD configurations (stage 6, NRD input copy on by
# default). NRD output is not bit-exact between runs (remaining RTXDI nondeterminism), so the
# reference of a configuration is the mean image of RUNS independent renders plus its run-to-run
# spread; tools/diag/check_nrd_reference.py accepts a render whose PSNR against the mean is not
# below the lowest PSNR of the reference runs minus a margin.
# Earlier reference sets are not modified; an existing output directory is refused.
# Usage: tools/native/make_nrd_reference.sh <out dir> [runs] [binary]
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="$1"; RUNS="${2:-20}"; BIN="${3:-$ROOT/.data/native/dxvk-core/remix_offscreen_render}"
[[ -e "$OUT" ]] && { echo "$OUT exists; reference sets are never overwritten" >&2; exit 2; }
mkdir -p "$OUT/runs"
DIAG_CONFIGS="nrd_native nrd_orbit dlsssr_nrd tue" "$ROOT/tools/diag/rtxdi_fix_determinism.sh" "$OUT/runs" "$RUNS" ref="$BIN"
python3 - "$OUT" "$RUNS" <<'PY'
import glob, json, os, sys
import numpy as np
from PIL import Image
out, runs = sys.argv[1], int(sys.argv[2])
L = lambda p: np.asarray(Image.open(p).convert("RGB"), dtype=np.float64)
def psnr(a, b):
    m = float(((a - b) ** 2).mean()); return 99.0 if m == 0 else 10 * np.log10(255 ** 2 / m)
meta = {"runs": runs, "configs": {}}
for cfg in ("nrd_native", "nrd_orbit", "dlsssr_nrd", "tue"):
    files = sorted(glob.glob(os.path.join(out, "runs", "ref", cfg, "run*", "out.png")))
    if len(files) < runs:
        print(f"{cfg}: only {len(files)} of {runs} renders"); sys.exit(1)
    ims = [L(f) for f in files]
    mean = np.mean(ims, axis=0)
    Image.fromarray(np.clip(np.rint(mean), 0, 255).astype(np.uint8)).save(os.path.join(out, f"{cfg}-mean.png"))
    np.save(os.path.join(out, f"{cfg}-mean.npy"), mean.astype(np.float32))
    ps = [psnr(i, mean) for i in ims]
    meta["configs"][cfg] = {"psnr_vs_mean_min": min(ps), "psnr_vs_mean_median": float(np.median(ps)),
                            "px_std": float(np.std(ims, axis=0).mean()), "distinct": len({open(f, 'rb').read() for f in files})}
    print(cfg, meta["configs"][cfg])
json.dump(meta, open(os.path.join(out, "reference.json"), "w"), indent=1)
PY
(cd "$OUT" && sha256sum *-mean.png *-mean.npy reference.json > SHA256SUMS)
{ echo "binary: $(sha256sum "$BIN")"; nvidia-smi --query-gpu=name,driver_version --format=csv,noheader; uname -r; echo "flags: $(grep -m1 -o -- '-march=[^ ]*' "$ROOT/tools/native/native_flags.sh") -ffp-contract=off"; echo "created: $(date -Is)"; } > "$OUT/CONFIG.txt"
