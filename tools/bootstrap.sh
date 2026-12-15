#!/usr/bin/env bash
# Odtwarza caly projekt RTX Remix Linux od zera, w ustalonej kolejnosci (audyt K5).
#
# Uzycie:
#   tools/bootstrap.sh            # wszystkie etapy
#   tools/bootstrap.sh sources    # tylko klonowanie zrodel + patche portu
#   tools/bootstrap.sh deps build # wybrane etapy
#
# Etapy:
#   sources - klonuje repozytoria z tools/port/sources.conf na przypietych
#             commitach i naklada patche portu z patches/<repo>/ (git am)
#   deps    - zaleznosci budowy (OpenUSD/oneTBB, Slang NVIDIA, spirv-val,
#             NGX, narzedzia tekstur, zasoby osadzane)
#   build   - Toolkit (repo.sh build), shadery, runtime, NRD, pluginy USD,
#             HdRemix.so, narzedzia tekstur, wdrozenie do Toolkitu
#   check   - szybka regresja (POSIX, lifecycle, offscreen, plugin HdRemix)
#
# Wymagania systemowe: git, curl, python3, g++ >= 13, cmake, ninja, meson,
# wine (tylko kompilacja shaderow), glslangValidator, patchelf, Vulkan loader,
# sterownik NVIDIA z obsluga ray tracingu.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
source "$ROOT/tools/env.sh"
N="$ROOT/tools/native"
stages=("$@")
[[ ${#stages[@]} -gt 0 ]] || stages=(sources deps build check)

step() { echo; echo "=== $*"; }

stage_sources() {
  mkdir -p "$ROOT/sources"
  while IFS='|' read -r name url base branch; do
    [[ -z "$name" || "$name" == \#* ]] && continue
    local dir="$ROOT/sources/$name"
    if [[ ! -d "$dir/.git" && ! -f "$dir/.git" ]]; then
      step "klonowanie $name ($base)"
      git clone -q "$url" "$dir"
    fi
    if [[ -z "$branch" ]]; then
      git -C "$dir" checkout -q "$base"
      continue
    fi
    if git -C "$dir" rev-parse -q --verify "refs/heads/$branch" >/dev/null; then
      echo "$name: galaz $branch juz istnieje - pomijam git am"
    else
      git -C "$dir" fetch -q origin "$base" 2>/dev/null || true
      git -C "$dir" checkout -q -b "$branch" "$base"
      git -C "$dir" -c user.name="RTX Remix Linux port" -c user.email="port@localhost" \
        am -q --committer-date-is-author-date "$ROOT/patches/$name"/*.patch
      local want; want="$(cat "$ROOT/patches/$name/HEAD" 2>/dev/null || true)"
      echo "$name: $(ls "$ROOT/patches/$name"/*.patch | wc -l) patchy, HEAD $(git -C "$dir" rev-parse --short HEAD) (eksport: ${want:0:7})"
    fi
    if [[ -f "$dir/.gitmodules" ]]; then
      git -C "$dir" submodule update --init --recursive -q
    fi
  done < "$ROOT/tools/port/sources.conf"
  # Kod uzywa <nrc/include/...>, a pakiet NRC ma katalog Include.
  local nrc="$ROOT/sources/dxvk-remix/submodules/nrc"
  [[ -e "$nrc/include" ]] || ln -s Include "$nrc/include"
}

stage_deps() {
  step "zaleznosci buildu"; "$N/fetch_build_deps.sh"
  step "zasoby osadzane (MDL, czcionki)"; "$N/gen_embedded_resources.sh"
  step "biblioteki NGX"; "$N/fetch_ngx_libs.sh"
  step "zrodla narzedzi tekstur"; "$N/fetch_texture_tools.sh"
}

stage_build() {
  step "Toolkit (repo.sh build)"; "$ROOT/tools/build.sh"
  step "shadery"; "$N/build_shaders.sh"
  step "GDeflate (RTX IO)"; "$N/build_gdeflate.sh"
  step "runtime dxvk-remix"; "$N/build_dxvk_native.sh"
  step "NRD"; "$N/build_nrd.sh"
  step "pluginy USD"; "$N/build_usd_plugins.sh"
  step "HdRemix.so"; "$N/build_hdremix_plugin.sh"
  step "narzedzia tekstur"; "$N/build_texture_tools.sh"; "$N/install_texture_tools.sh"
  step "narzedzia RTX IO"; "$N/build_rtxio_tools.sh"
  step "wdrozenie do Toolkitu"; "$N/install_hdremix_toolkit.sh"
}

stage_check() {
  step "testy POSIX"; "$N/run_posix_tests.sh"
  step "lifecycle"; "$N/run_runtime_lifecycle_tests.sh"
  step "offscreen"; "$N/run_offscreen_regression.sh"
  step "plugin HdRemix"; "$N/run_hdremix_plugin_tests.sh"
  step "RTX IO: zgodnosc narzedzi"; "$ROOT/tools/tests/rtxio_roundtrip_test.sh"
  step "RTX IO: paczki w runtime"; "$N/run_asset_package_tests.sh"
}

for s in "${stages[@]}"; do
  case "$s" in
    sources|deps|build|check) "stage_$s" ;;
    *) echo "Nieznany etap: $s (sources|deps|build|check)" >&2; exit 2 ;;
  esac
done
echo; echo "bootstrap: gotowe (${stages[*]})"
