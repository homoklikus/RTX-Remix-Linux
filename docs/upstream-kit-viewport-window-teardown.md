# Upstream: race przy niszczeniu surowych okien viewportu w Kit (X11/GLX)

Status: **lokalna diagnoza, nieopublikowana**. Nie wysyłać do NVIDIA bez
zgody użytkownika. Materiał dotyczy Kitu 110.1.1 (Kit kernel + rozszerzenia
`omni.kit.scene_view.opengl`, `omni.kit.viewport.*`) na Linuksie z X11/GLX.

## Objaw

Skrypt `tools/tests/headless_viewport_probe.py` w jednym procesie Kitu
wielokrotnie wykonuje:

```python
window = vp_util.create_viewport_window(f"Probe Viewport {i}", width=320, height=180)
await frames(4)
# ... ustawienie kamery, opcjonalny capture ...
window.destroy()
await frames(4)
```

Przy 6 cyklach proces kończy się SIGSEGV lub SIGABRT na wszystkich trzech
backendach renderera:

* `storm` (`HdStormRendererPlugin`),
* `rtx` (`RealTimePathTracing`),
* `remix` (`HdRemixRendererPlugin` — nasz delegat; również z wyłączonym
  renderowaniem HdRemix przez `--no-window`),
* także bez `--no-window`.

Crashe występują nieregularnie (po kilku cyklach), co wskazuje na race
teardownu, a nie deterministyczny błąd jednego wywołania.

## Powtórzenie

```bash
source tools/env.sh
RTX_VP_OUT="$PWD/.data/native/tests/stage5_viewport/remix_0" \
PROBE_CYCLES=6 \
tools/run-toolkit.sh --headless --no-window \
  --/app/renderer/backend=remix --/crashreporter/enabled=false \
  --exec "\"$PWD/tools/tests/headless_viewport_probe.py\""
```

Analogicznie dla `storm` i `rtx` (zmiana `--/app/renderer/backend=`), z i bez
`--no-window`.

Logi i backtrace'y z tej maszyny:
`.data/native/tests/stage5_viewport/` (`bt_remix_*.txt`, `bt_storm_*.txt`,
`bt_rtx_*.txt`, katalogi `storm_*`, `rtx_*`, `remix_*`).

## Backtrace (przykłady)

* Remix (SIGSEGV): wątek błędu ma `#0 libGLX.so.0`; pozostałe wątki to TBB,
  `DxvkStateCache::workerFunc` itd. — **brak ramek HdRemix** w wątku
  powodującym błąd.
* Storm (SIGSEGV): `#0 libomni.ui.so`, dalej wątki `carb.imaging`/`IlmThread`.
* RTX (SIGABRT): abort w libc, wątki `carb.tasking`, TBB; brak ramek HdRemix.

W logach Kitu podczas teardownu pojawiają się błędy
`[omni.kit.scene_view.opengl] No UsdRender.Product was found at
'/Render/OmniverseKit/HydraTextures/omni_kit_widget_viewport_ViewportTexture_0'`
oraz ślady `libcarb.glinterop.plugin.so` / `libgpu.foundation.plugin.so`.

## Klasyfikacja

* Problem należy do teardownu okna/viewportu w Kit (`omni.kit.scene_view.opengl`
  / `carb.glinterop` / X11/GLX), nie do delegata Hydry HdRemix: występuje
  identycznie na Storm i Omniverse RTX, a backtrace błędu nie zawiera kodu
  HdRemix.
* Nie blokuje to:
  * 5-cyklowego testu `tools/native/run_hdremix_plugin_tests.sh`,
  * 100-cyklowego `tools/native/run_runtime_lifecycle_tests.sh`,
  * ukrycia/pokazania viewportu StageCraft (`hdremix_stagecraft_test.py`),
  * testów integracyjnych i scenowych.
* Sugerowane obejście po stronie aplikacji: nie tworzyć/niszczyć wielu
  surowych okien viewportu w jednym procesie; używać jednego okna StageCraft
  i przełączać widoczność. Dla skryptów jednorazowych zamykanie okna
  (`window.destroy()`) przed `app.post_quit()` jest bezpieczniejsze, choć
  oficjalne testy kończą się poprawnie również bez tego w ich wzorcu.

## Co warto zgłosić upstream

Minimalna reprodukcja (6× create/destroy w jednym procesie headless, bez
HdRemix — wystarczy backend `storm`), backtrace'y z symbolem/bez symboli,
wersja Kitu `110.1.1`, system Linux X11/GLX (NVIDIA 620.70.10) oraz informacja,
że problem nie występuje przy pojedynczym oknie i przy przełączaniu
widoczności StageCraft.
