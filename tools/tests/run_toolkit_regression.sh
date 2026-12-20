#!/usr/bin/env bash
# Regresja Toolkitu na natywnym Linuksie (testy --exec w aplikacji Kit).
#
# Uzycie:  tools/tests/run_toolkit_regression.sh [nazwa_testu ...]
# TOOLKIT_EXTRA_ARGS: dodatkowe argumenty Kitu dla kazdego testu (np. ustawienia --/...=...).
# Wyniki:  $RTX_TEST_RUN_DIR/toolkit-regression/<test>.log (domyslnie .data/tmp/test-runs/<czas>/), podsumowanie na koncu; wczesniejsze wyniki zostaja.
#
# Testy z viewportem potrzebuja sesji graficznej; skrypt przejmuje zmienne
# DISPLAY/WAYLAND_DISPLAY z biezacej sesji albo wyszukuje sesje uzytkownika.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$ROOT/tools/env.sh"
OUT="${TOOLKIT_REGRESSION_OUT:-${RTX_TEST_RUN_DIR:-$RTX_REMIX_DATA_DIR/tmp/test-runs/$(date +%Y%m%d-%H%M%S)}/toolkit-regression}"
mkdir -p "$OUT"
RUN="$ROOT/tools/run-toolkit.sh"
T="$ROOT/tools/tests"

# Sesja graficzna (np. gdy skrypt jest uruchamiany z uslugi bez srodowiska GUI).
uid="$(id -u)"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$uid}"
if [[ -z "${WAYLAND_DISPLAY:-}" && -S "$XDG_RUNTIME_DIR/wayland-0" ]]; then
  export WAYLAND_DISPLAY=wayland-0
fi
if [[ -z "${DISPLAY:-}" ]]; then
  xw="$(pgrep -a Xwayland | grep -oE ' :[0-9]+' | head -1 | tr -d ' ')"
  [[ -n "$xw" ]] && export DISPLAY="$xw"
fi
if [[ -z "${XAUTHORITY:-}" ]]; then
  xa="$(ls "$XDG_RUNTIME_DIR"/xauth_* 2>/dev/null | head -1)"
  [[ -n "$xa" ]] && export XAUTHORITY="$xa"
fi
export DBUS_SESSION_BUS_ADDRESS="${DBUS_SESSION_BUS_ADDRESS:-unix:path=$XDG_RUNTIME_DIR/bus}"

declare -A RESULT
kit_exec() { # nazwa backend skrypt [dodatkowe argumenty Kitu]
  local name="$1" backend="$2" script="$3"; shift 3
  local vp="$OUT/$name"
  mkdir -p "$vp"
  echo "== $name (backend=$backend)"
  RTX_VP_OUT="$vp" timeout "${TEST_TIMEOUT:-900}" "$RUN" --headless \
    --/app/renderer/backend="$backend" --/crashreporter/enabled=false "$@" ${TOOLKIT_EXTRA_ARGS:-} \
    --exec "\"$script\"" > "$OUT/$name.log" 2>&1
  local rc=$?
  # Sukces: kod 0, brak "PROBE FAIL"/Traceback oraz dowod wykonania testu
  # (PROBE PASS albo niepusty zrzut w testach bez wlasnego werdyktu).
  local log="$OUT/$name.log"
  if [[ $rc -eq 0 ]] && ! grep -qE "PROBE FAIL|Traceback|match: False" "$log" && \
     grep -qE "^PROBE PASS|PROBE captured: .* [1-9][0-9]*$|match: True" "$log"; then
    RESULT[$name]="PASS"
  else
    RESULT[$name]="FAIL (rc=$rc)"
    grep -E "PROBE FAIL|Traceback|Error" "$OUT/$name.log" | head -5
  fi
  echo "   ${RESULT[$name]}"
}

run_services() {
  echo "== services (REST :8011, MCP :18014)"
  "$RUN" --no-window --/crashreporter/enabled=false > "$OUT/services_app.log" 2>&1 &
  local pid=$!
  local ok=1
  for _ in $(seq 1 120); do
    if curl -fs http://127.0.0.1:8011/status >/dev/null 2>&1; then ok=0; break; fi
    sleep 1
  done
  if [[ $ok -eq 0 ]] && python3 "$T/services_probe.py" > "$OUT/services.log" 2>&1 && grep -q "SERVICES PROBE PASS" "$OUT/services.log"; then
    RESULT[services]="PASS"
  else
    RESULT[services]="FAIL"
  fi
  kill "$pid" 2>/dev/null; wait "$pid" 2>/dev/null
  echo "   ${RESULT[services]}"
}

run_comfyui() {
  local py="$RTX_REMIX_DATA_DIR/comfyui/venv/bin/python"
  local main="$RTX_REMIX_DATA_DIR/comfyui/ComfyUI/main.py"
  if [[ ! -x "$py" || ! -f "$main" ]]; then RESULT[comfyui]="SKIP (brak ComfyUI w .data/comfyui)"; return; fi
  "$py" "$main" --port 8190 --cpu > "$OUT/comfyui_server.log" 2>&1 &
  local cpid=$!
  for _ in $(seq 1 120); do curl -fs http://127.0.0.1:8190/ >/dev/null 2>&1 && break; sleep 1; done
  COMFYUI_PORT=8190 kit_exec comfyui storm "$T/comfyui_connect_test.py"
  kill "$cpid" 2>/dev/null; wait "$cpid" 2>/dev/null
}

ALL=(remix_features scene_features depth integration rtx_storm rtx_rtx rtx_remix ai_settings l10n texture_tools rtxio usdg services comfyui)
SEL=("$@"); [[ ${#SEL[@]} -gt 0 ]] || SEL=("${ALL[@]}")
for t in "${SEL[@]}"; do
  case "$t" in
    remix_features) kit_exec "$t" remix "$T/hdremix_remix_features_test.py" ;;
    scene_features) kit_exec "$t" remix "$T/hdremix_scene_features_test.py" ;;
    depth)          HDREMIX_DEBUG_AOV=1 kit_exec "$t" remix "$T/hdremix_depth_test.py" ;;
    integration)    kit_exec "$t" remix "$T/hdremix_integration_test.py" ;;
    rtx_storm)      kit_exec "$t" storm "$T/rtx_scene_test.py" ;;
    rtx_rtx)        kit_exec "$t" rtx   "$T/rtx_scene_test.py" ;;
    rtx_remix)      kit_exec "$t" remix "$T/rtx_scene_test.py" ;;
    ai_settings)    RTX_TEST_DIR="$OUT/ai-settings-dir" RTX_REMIX_LANGUAGE=pl kit_exec "$t" remix "$T/ai_settings_test.py" --no-window ;;
    l10n)           RTX_TEST_DIR="$OUT/l10n-dir" RTX_REMIX_LANGUAGE=pl kit_exec "$t" storm "$T/l10n_test.py" ;;
    texture_tools)  kit_exec "$t" storm "$T/texture_tools_test.py" --no-window ;;
    rtxio)          kit_exec "$t" storm "$T/rtxio_toolkit_test.py" --no-window ;;
    usdg)           USDG_PACKAGE="$RTX_REMIX_DATA_DIR/generated/usdg/bricks.usdg" \
                    USDG_SOURCE_DIR="$RTX_REMIX_DATA_DIR/generated/pbrify-bricks" \
                    kit_exec "$t" storm "$T/usdg_assets_test.py" --no-window ;;
    services)       run_services ;;
    comfyui)        run_comfyui ;;
    *) echo "Nieznany test: $t" >&2; RESULT[$t]="UNKNOWN" ;;
  esac
done

echo
echo "== Podsumowanie"
fail=0
for t in "${SEL[@]}"; do
  printf '%-16s %s\n' "$t" "${RESULT[$t]:-?}"
  [[ "${RESULT[$t]:-}" == PASS || "${RESULT[$t]:-}" == SKIP* ]] || fail=1
done
exit $fail
