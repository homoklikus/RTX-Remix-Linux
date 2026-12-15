#!/usr/bin/env bash
# Wdraża zbudowany natywny delegat HdRemix.so do pakietu rozszerzenia
# lightspeed.hydra.remix.core używanego przez Toolkit (tylko Linux).
set -euo pipefail

_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$_ROOT/tools/env.sh"

NATIVE_DIR="${RTX_REMIX_DATA_DIR}/native/hdremix"
EXT_DIR="${RTX_REMIX_HDREMIX_TOOLKIT_DIR:-$RTX_REMIX_BUILD_DIR/linux-x86_64/release/exts/lightspeed.hydra.remix.core/deps/hdremix}"

if [[ ! -f "$NATIVE_DIR/HdRemix.so" ]]; then
  echo "Brak $NATIVE_DIR/HdRemix.so (uruchom tools/native/build_hdremix_plugin.sh)" >&2
  exit 1
fi
if [[ ! -d "$EXT_DIR" ]]; then
  echo "Brak katalogu pakietu hdremix w Toolkicie: $EXT_DIR (uruchom tools/build.sh)" >&2
  exit 1
fi

TARGET_DIR="$(readlink -f "$EXT_DIR")"
ln -sfn "$NATIVE_DIR/HdRemix.so" "$TARGET_DIR/HdRemix.so"

# Biblioteki AI (NRD + oficjalne feature NGX) obok HdRemix.so.
if [[ -x "$_ROOT/tools/native/install_ai_runtime_libs.sh" ]]; then
  "$_ROOT/tools/native/install_ai_runtime_libs.sh" "$NATIVE_DIR"
fi
for lib in "$NATIVE_DIR"/libNRD.so "$NATIVE_DIR"/libnvidia-ngx-dlss.so.* "$NATIVE_DIR"/libnvidia-ngx-dlssd.so.* "$NATIVE_DIR"/libnvidia-ngx-dlssg.so.*; do
  [[ -e "$lib" ]] && ln -sfn "$lib" "$TARGET_DIR/$(basename "$lib")"
done

# HdRemix.so jest konsolidowany z biblioteką usdg.so z katalogu natywnego.
# USD automatycznie ładuje plugin USDGFileFormat z pakietu hdremix
# (usd/plugins/usdg/resources/plugInfo.json). Wskazanie tej samej instancji
# pliku (ten sam i-węzeł) zapobiega dwukrotnej rejestracji TfType.
NATIVE_USDG="${RTX_REMIX_DATA_DIR}/native/usd-plugins/usdg/usdg.so"
if [[ -f "$NATIVE_USDG" && -d "$TARGET_DIR/usd/plugins/usdg" ]]; then
  ln -sfn "$NATIVE_USDG" "$TARGET_DIR/usd/plugins/usdg/usdg.so"
  if [[ -d "$TARGET_DIR/usd/plugins/usdg/resources" ]]; then
    ln -sfn "$NATIVE_USDG" "$TARGET_DIR/usd/plugins/usdg/resources/usdg.so"
  fi
  echo "Podłączono wspólną bibliotekę USDG: $NATIVE_USDG"
fi

PLUGINFO="$TARGET_DIR/plugInfo.json"
if [[ ! -f "$PLUGINFO" ]]; then
  cp "$NATIVE_DIR/plugInfo.json" "$PLUGINFO"
else
  python3 - "$PLUGINFO" <<'PY'
import json, pathlib, sys
path = pathlib.Path(sys.argv[1])
data = json.loads(path.read_text(encoding="utf-8"))
changed = False
for plugin in data.get("Plugins", []):
    if plugin.get("Name") == "HdRemix" or plugin.get("LibraryPath", "").endswith(".dll"):
        if plugin.get("LibraryPath") != "HdRemix.so" and plugin.get("Name") == "HdRemix":
            plugin["LibraryPath"] = "HdRemix.so"
            changed = True
if changed:
    path.write_text(json.dumps(data, indent=4) + "\n", encoding="utf-8")
print(f"plugInfo.json: {path} (LibraryPath={'HdRemix.so' if changed else 'bez zmian'})")
PY
fi
echo "Wdrożono $NATIVE_DIR/HdRemix.so -> $TARGET_DIR/HdRemix.so"
