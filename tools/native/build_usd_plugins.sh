#!/usr/bin/env bash
# Buduje natywne pluginy USD z źródeł dxvk-remix (RemixCategories, RemixParticleSystem)
# i instaluje je w pakiecie rtx-remix-hdremix używanym przez Toolkit.
#
# Pluginy w pakiecie NVIDIA są tylko dla Windows (.dll). Schematy są codeless,
# więc wystarczy zarejestrować TfType natywną biblioteką .so.
#
# Użycie: tools/native/build_usd_plugins.sh

set -euo pipefail

_SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
# shellcheck source=/dev/null
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/native_flags.sh"
# shellcheck source=/dev/null
source "$_SCRIPT_DIR/../env.sh"

PLUGINS_SRC="$RTX_REMIX_SOURCES_DIR/dxvk-remix/src/usd-plugins"
USD_SRC="$RTX_REMIX_DATA_DIR/src/OpenUSD-25.11"
TBB_INC="$RTX_REMIX_DATA_DIR/src/oneTBB-2021.13.0/include"
USD_LIBS="$(ls -d "$RTX_REMIX_BUILD_DIR"/linux-x86_64/release/extscache/omni.usd.libs-*/bin 2>/dev/null | head -1)"
OUT_DIR="$RTX_REMIX_DATA_DIR/native/usd-plugins"
HDREMIX_DIR="$PM_PACKAGES_ROOT/chk/rtx-remix-hdremix"

if [[ ! -d "$USD_SRC/pxr/usd/usd" ]]; then
    echo "Brak źródeł OpenUSD w $USD_SRC (potrzebne nagłówki USD)." >&2
    exit 1
fi
if [[ ! -d "$USD_LIBS" ]]; then
    echo "Brak bibliotek USD w $USD_LIBS (uruchom najpierw build)." >&2
    exit 1
fi

build_usdg_plugin() {
    mkdir -p "$OUT_DIR/usdg"
    # -Wl,-Bsymbolic: plugin ma wlasna kopie Logger::s_instance (jak DLL na
    # Windows); bez tego dochodzi do preempcji symboli i podwojnego zniszczenia
    # Loggera w procesie hosta.
    g++ -std=c++17 -fPIC -shared -O2 -w -Wl,-Bsymbolic -DUSDG_IMPLEMENTATION \
        -I"$USD_CONFIG_INC" -I"$USD_SRC" -I"$TBB_INC" \
        -I"$PLUGINS_SRC/usdg" -I"$PLUGINS_SRC/usdg/include" \
        -I"$RTX_REMIX_SOURCES_DIR/dxvk-remix/src" \
        "$PLUGINS_SRC/usdg/usdgFileFormat.cpp" \
        "$PLUGINS_SRC/usdg/usdgResolver.cpp" \
        "$RTX_REMIX_ROOT/tools/native/platform/dxvk_log_linux.cpp" \
        -o "$OUT_DIR/usdg/usdg.so" -Wl,-soname,usdg.so \
        -L"$USD_LIBS" \
        -lusd_tf -lusd_usd -lusd_usdGeom -lusd_sdf -lusd_vt -lusd_gf -lusd_arch -lusd_plug \
        -lusd_trace -ltbb -lpthread
    echo "Zbudowano $OUT_DIR/usdg/usdg.so"
}

build_plugin() {
    local name="$1"
    mkdir -p "$OUT_DIR/$name"
    g++ -std=c++17 -fPIC -shared -O2 -w -Wl,-Bsymbolic \
        -I"$USD_CONFIG_INC" -I"$USD_SRC" -I"$TBB_INC" -I"$PLUGINS_SRC/$name" \
        "$PLUGINS_SRC/$name"/*.cpp -o "$OUT_DIR/$name/$name.so" -Wl,-soname,"$name.so" \
        -L"$USD_LIBS" \
        -lusd_tf -lusd_usd -lusd_usdGeom -lusd_sdf -lusd_vt -lusd_gf -lusd_arch -lusd_plug
    echo "Zbudowano $OUT_DIR/$name/$name.so"
}

install_plugin() {
    local name="$1"
    local target
    target="$(ls -d "$HDREMIX_DIR"/*/usd/plugins/"$name" 2>/dev/null | head -1)"
    if [[ -z "$target" ]]; then
        echo "Nie znaleziono katalogu pluginu $name w pakiecie hdremix." >&2
        return 1
    fi
    # Symlink zachowuje wspólną tożsamość biblioteki (i-węzeł) między
    # katalogiem natywnym a pakietem hdremix. Dzięki temu biblioteka usdg.so
    # linkowana do HdRemix.so nie jest ładowana po raz drugi przez USD.
    ln -sfn "$OUT_DIR/$name/$name.so" "$target/$name.so"
    if [[ -d "$target/resources" ]]; then
        ln -sfn "$OUT_DIR/$name/$name.so" "$target/resources/$name.so"
    fi
    # USD ładuje bibliotekę wskazaną w LibraryPath; na Linuksie to .so.
    local pluginfo="$target/plugInfo.json"
    [[ -f "$pluginfo" ]] || pluginfo="$target/resources/plugInfo.json"
    python3 - "$pluginfo" "$name" <<'PY'
import json, pathlib, sys
path, name = pathlib.Path(sys.argv[1]), sys.argv[2]
data = json.loads(path.read_text(encoding="utf-8"))
for plugin in data.get("Plugins", []):
    plugin["LibraryPath"] = f"{name}.so"
path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
print(f"Zaktualizowano {path} (LibraryPath={name}.so)")
PY
}

# Parser Sdr dla MDL (odpowiednik sdrMdl.dll z pakietu HdRemix dla Windows):
# nadaje wezlom AperturePBR_* identyfikator z nazwa materialu, tak jak na Windows.
build_sdr_mdl_plugin() {
    local src="$RTX_REMIX_SOURCES_DIR/dxvk-remix/src/hdremix-linux/sdrMdl"
    mkdir -p "$OUT_DIR/sdrMdl"
    g++ -std=c++17 -fPIC -shared -O2 "${NATIVE_PORT_WARN_FLAGS[@]}" -Wl,-Bsymbolic \
        -I"$USD_CONFIG_INC" -I"$USD_SRC" -I"$TBB_INC" \
        "$src/sdrMdlParser.cpp" -o "$OUT_DIR/sdrMdl/sdrMdl.so" -Wl,-soname,sdrMdl.so \
        -L"$USD_LIBS" -lusd_sdr -lusd_sdf -lusd_tf -lusd_vt -lusd_ar -lusd_arch -lusd_plug \
        -Wl,-rpath,'$ORIGIN'
    cp "$src/plugInfo.json" "$OUT_DIR/sdrMdl/plugInfo.json"
    echo "Zbudowano $OUT_DIR/sdrMdl/sdrMdl.so"
}

install_sdr_mdl_plugin() {
    local root
    root="$(ls -d "$HDREMIX_DIR"/*/ 2>/dev/null | head -1)"
    [[ -n "$root" && -d "$root/sdrMdl" ]] || { echo "Brak katalogu sdrMdl w pakiecie hdremix" >&2; return 1; }
    ln -sfn "$OUT_DIR/sdrMdl/sdrMdl.so" "$root/sdrMdl/sdrMdl.so"
    python3 - "$root" <<'PY2'
import json, pathlib, sys
root = pathlib.Path(sys.argv[1])
info = root / "sdrMdl" / "resources" / "plugInfo.json"
data = json.loads(info.read_text(encoding="utf-8"))
for plugin in data.get("Plugins", []):
    plugin["LibraryPath"] = "sdrMdl.so"
info.write_text(json.dumps(data, indent=4) + "\n", encoding="utf-8")
# Pakiet rejestruje tylko usd/plugins/*/resources/; dodaj parser MDL.
top = root / "plugInfo.json"
top_data = json.loads(top.read_text(encoding="utf-8"))
includes = top_data.setdefault("Includes", [])
if "sdrMdl/resources/" not in includes:
    includes.append("sdrMdl/resources/")
    top.write_text(json.dumps(top_data, indent=4) + "\n", encoding="utf-8")
print(f"sdrMdl: {info} (LibraryPath=sdrMdl.so), Includes={includes}")
PY2
}

build_plugin RemixCategories
build_plugin RemixParticleSystem
build_usdg_plugin
build_sdr_mdl_plugin
install_plugin RemixCategories || true
install_plugin RemixParticleSystem || true
install_plugin usdg || true
install_sdr_mdl_plugin
