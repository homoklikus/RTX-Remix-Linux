#!/usr/bin/env bash
# Checks that the Linux Toolkit starts with privacy defaults: no crash dump
# upload URL, Omniverse consent off, flux Sentry telemetry off.
# Usage: tools/tests/run_privacy_check.sh [out dir]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
OUT="${1:-${RTX_TEST_RUN_DIR:-$ROOT/.data/tmp/test-runs/$(date +%Y%m%d-%H%M%S)}/privacy}"
mkdir -p "$OUT"
"$ROOT/tools/run-toolkit.sh" --headless --/app/renderer/backend=remix \
  --exec "\"$ROOT/tools/tests/print_privacy_settings.py\"" > "$OUT/toolkit.log" 2>&1 || true
python3 - "$OUT/toolkit.log" <<'EOF'
import json, re, sys
text = open(sys.argv[1], errors="replace").read()
m = re.search(r"PRIVACY_SETTINGS (\{.*\})", text)
if not m:
    print("FAIL privacy: settings not printed"); sys.exit(1)
d = json.loads(m.group(1))
checks = {
    "crash dump upload URL empty": d["/crashreporter"].get("url", "x") == "",
    "privacy.performance off": d["/privacy"].get("performance") is False,
    "privacy.usage off": d["/privacy"].get("usage") is False,
    "privacy.personalization off": d["/privacy"].get("personalization") is False,
    "telemetry.enableAnonymousData off": d["/telemetry"].get("enableAnonymousData") is False,
    "flux Sentry telemetry off": d["/exts/omni.flux.telemetry.core"].get("enabled") is False,
}
bad = [k for k, ok in checks.items() if not ok]
for k, ok in checks.items():
    print(("PASS " if ok else "FAIL ") + k)
sys.exit(1 if bad else 0)
EOF
