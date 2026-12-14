# RTX Remix Linux — kamień milowy 1 natywnego Runtime

**Data:** 2026-12-14  
**Zakres:** uporządkowanie portu po audycie upstream, testy cyklu życia, regresja
renderowania, regresja Toolkitu i zabezpieczenie kamienia milowego.  
**Ograniczenie:** `HdRemix.so` nie jest jeszcze implementowany; etap IV pozostaje
wstrzymany do niezależnej oceny tego kamienia milowego.

## 1. Repozytoria i commity

- Projekt główny: commit zmian po audycie (zob. koniec dokumentu), tag
  `native-runtime-milestone-1`.
- `sources/dxvk-remix`: bazowy port `568bbd1` + poprawki:
  - `30c646d` — `WorkerThreadPool::m_numTasks{0}` (upstream patch 0009),
  - `86fc7bb` — standardowe `sizeof(type)` w publicznym nagłówku i Bridge
    (upstream patch 0010),
  - `8d46214` — bezwarunkowa kolejność konstrukcji `FileWatch` przed
    `AssetDataManager` (upstream patch 0004),
  - `b2b8260` — D3D9 `shaderDrawParameters` (upstream patch 0006),
  - `3d657ea` — D3D11 poprawne pole `vulkan11Features.shaderDrawParameters`
    (upstream patch 0007),
  - `9dd6721` — SER przez `DxvkDeviceFeatures` (upstream patch 0008),
  - `83f9192` — stan zamykania native runtime związany z `DxvkDevice`
    (`std::once_flag` + `DxvkDevice::shutdownNativeRuntime()`).
- `sources/toolkit-remix`: `6f864ca` — test `test_ui_hook.py` uwzględnia
  aktywny `glyph_map` czcionek (poprzednio przechodził tylko przy wyłączonym
  mapowaniu znaków).
- Materiały NVIDIA: `docs/upstream-contributions/` (nadal szkice lokalne,
  nieopublikowane); status weryfikacji: `docs/upstream-contributions/VERIFICATION.md`.

## 2. Wdrożone poprawki

### 2.1. `g_shutdownDevices` -> stan na urządzeniu

Poprzedni globalny rejestr surowych wskaźników `const DxvkDevice*` zastąpiono
członkiem `std::once_flag m_nativeRuntimeShutdownOnce` w `DxvkDevice` oraz
metodą `DxvkDevice::shutdownNativeRuntime()`. Funkcja
`dxvk::shutdownNativeRuntime(const Rc<DxvkDevice>&)` deleguje do metody.

Właściwości:

- stan zamykania należy do konkretnego obiektu urządzenia; nowe urządzenie pod
  tym samym adresem ma własny, świeży `once_flag`,
- wielokrotne wywołanie na istniejącym urządzeniu jest idempotentne,
- równoległe wywołania z wielu wątków są serializowane przez `std::call_once`
  (wszyscy wywołujący czekają na zakończenie teardownu),
- brak globalnego rejestru adresów i brak wycieku/ponownego użycia klucza,
- kontrakt: wywołujący trzyma `Rc<DxvkDevice>` przez czas wywołania; po
  zwolnieniu ostatniego `Rc` test nie wywołuje metod urządzenia.

### 2.2. Pozostałe poprawki portu i upstream

- `WorkerThreadPool::m_numTasks` zainicjalizowane `{ 0 }`; test in-tree z
  `EXPECT_FIXED=1` przechodzi (wcześniej `3452816845`).
- `public/include/remix/remix.h:731` i `bridge/src/util/util_remixapi.cpp`
  używają `sizeof(type)` z nawiasami (reszta wewnętrznych wystąpień była już
  naprawiona wcześniej).
- `FileWatch` jest konstruowany w `AssetDataManager` bezwarunkowo (usunięto
  lokalne `#ifndef _WIN32`), zgodnie z upstream patch 0004.
- D3D9/D3D11/SER zastosowane jako osobne commity; tymczasowy lokalny kod SER
  z `8ea189e` został zastąpiony docelową implementacją z `DxvkDeviceFeatures`.
- `build_dxvk_native.sh` obsługuje `NATIVE_BUILD_JOBS` (domyślnie 4) oraz
  `NATIVE_SANITIZE=address,undefined` (wspólny parsing we wszystkich skryptach
  natywnych); zachowano `NATIVE_SANITIZE=1` jako alias ASan.
- **ODR Loggera w pluginie USDG:** `usdg.so` ma własną kopię
  `Logger::s_instance` obok runtime; linkowanie bez `-Wl,-Bsymbolic` powodowało
  preempcję symbolu i podwójne zniszczenie obiektu przy wyjściu (`basic_ofstream
  invalid vptr` w UBSan). `tools/native/build_usd_plugins.sh` buduje teraz
  pluginy USD z `-Wl,-Bsymbolic` i odtwarzalnie buduje `usdg.so` z
  `sources/dxvk-remix`; po przebudowie problem zniknął, a testy USDG nadal
  przechodzą.
- **UBSan — nowe znalezisko upstream:** `RtxOption<T>::getOptionType()` była
  nie-statyczną metodą wywoływaną w inicjalizatorze klasy bazowej przed
  skonstruowaniem obiektu pochodnego (`rtx_option.h:629,652,672`). UBSan
  zgłaszał `member call ... invalid vptr`. Poprawka `8b97f43` czyni metodę
  `static`; przygotowano `patches/0012`, `issues/issue-12`, `prs/pr-08`.

## 3. Testy cyklu życia Runtime

Pliki:

- `tools/native/tests/runtime_lifecycle_tests.cpp`,
- `tools/native/run_runtime_lifecycle_tests.sh`.

Scenariusze i wyniki dla pełnego przebiegu (`VALIDATION=1`, 100 cykli):

### 3.1. `cycles` — 100 cykli + warmup

- Każdy cykl: `DxvkInstance` -> `DxvkAdapter` -> `DxvkDevice` (z pełną
  inicjalizacją `RtxInitializer`, watków pipeline/texture/geometry) ->
  `RtxContext` + `createCommandList()` + `resetScreenResolution(64×64)` ->
  `shutdownNativeRuntime(device)` wywołane **dwukrotnie** na żywym urządzeniu
  -> zwolnienie `Rc` (kontekst, urządzenie, adapter, instancja).
- **101 urządzeń** (warmup + 100), **101 teardownów** w logu (drugie wywołanie
  nie powtarza teardownu), `SCENARIO cycles RESULT OK`.
- Deskryptory plików: `baseline=17`, `final=17`, `delta=0` (łącznie 100 cykli,
  bez wycieku FD).
- Pamięć (VmRSS): `baseline=148592 KiB`, próbki po 10 cyklach:
  `166648, 166952, 167204, 171344, 171392, 172088, 172320, 172328, 172328,
  172336 KiB`; `final=172336 KiB`, wzrost `+23744 KiB` (~23.2 MiB) z
  wyraźnym plateau (między cyklem 69 a 99: +16 KiB). Limit testu 64 MiB.
- Adresy urządzeń: **82 unikalne, 18 ponownych użyć** w 100 cyklach —
  faktycznie przetestowano ponowne użycie adresu obiektu przy nowym,
  niezależnym stanie zamknięcia.
- Brak komunikatów `common device objects were not disposed of`; walidacja
  Vulkan: 0 błędów/VUID.

### 3.2. `active-workers`

- 5 iteracji: urządzenie + `RtxContext` + zasoby, prewarming włączony
  (`RTX_ASYNC_SHADER_PREWARMING=1`), 10 ms na start zadań, następnie
  `shutdownNativeRuntime` w trakcie pracy watków i przy żywym kontekście.
- `SCENARIO active-workers RESULT OK`, 5/5 teardownów, 0 błędów walidacji,
  brak niezamkniętych obiektów.

### 3.3. `concurrent-shutdown`

- 8 wątków równolegle wywołuje `shutdownNativeRuntime` na tym samym urządzeniu
  (każdy z własnym `Rc`), po ich zakończeniu główny wątek wywołuje funkcję
  jeszcze dwa razy; następnie urządzenie jest niszczone i tworzone jest drugie,
  które także jest zamykane wielokrotnie.
- `SCENARIO concurrent-shutdown RESULT OK`, dokładnie 2 teardowny dla 2
  urządzeń (po jednym na urządzenie), 0 błędów walidacji.

### 3.4. Sanitizery (ASan + LSan + UBSan)

- Zbudowano osobne archiwum `dxvk-core-san` z `NATIVE_SANITIZE=address,undefined`
  (232 moduły, 0 błędów, 27 pominiętych Windows-only).
- Pełny przebieg `NATIVE_BUILD_DIR=.data/native/dxvk-core-san
  NATIVE_SANITIZE=address,undefined tools/native/run_runtime_lifecycle_tests.sh`
  z `ASAN_OPTIONS=detect_leaks=1:abort_on_error=1:halt_on_error=1`,
  `LSAN_OPTIONS=exitcode=23:suppressions=lsan.supp`,
  `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` i walidacją Vulkan:
  - `cycles` 100 + warmup: `SCENARIO cycles RESULT OK`, 101 teardownów,
    `fd 24 -> 24` (`fd_delta=0`), 83 unikalne adresy / 17 ponownych użyć
    adresu, RSS (ASan shadow/quarantine) `798280 -> 967604 KiB`, limit RSS
    wyłączony jawnie (`--rss-limit-kb 0`), leak-check przez LSan,
  - `active-workers` 5 iteracji: OK, 5/5 teardownów,
  - `concurrent-shutdown`: OK, 2/2 teardowny,
  - 0 błędów UBSan, 0 błędów walidacji Vulkan, 0 wycieków z kodu
    `dxvk-remix`/`runtime_lifecycle_tests` po jawnej liście suppresji.
- **Znaleziska UBSan naprawione w porcie:**
  - `RtxOption<T>::getOptionType()` wywoływane jako metoda niestatyczna w
    inicjalizatorze klasy bazowej (`rtx_option.h:629,652,672`; `invalid vptr`).
    Poprawka `8b97f43` (`static`), patch upstream `0012`.
  - `SHA1Update` wołał `memcpy` z `nullptr` i `len=0` przy
    `Sha1Hash::compute(nullptr, 0)` w `dxvk_state_cache.cpp:28` (`nonnull`
    UBSan). Poprawka `0ad8cdc`, patch upstream `0013`.
- **ODR/Logger w pluginie USDG:** `usdg.so` definiował własny
  `dxvk::Logger::s_instance` obok runtime; bez `-Wl,-Bsymbolic` dochodziło do
  preempcji symboli i podwójnego zniszczenia `Loggera` przy wyjściu (UBSan
  `basic_ofstream invalid vptr`). `tools/native/build_usd_plugins.sh` buduje
  teraz wszystkie pluginy z `-Wl,-Bsymbolic`, a `usdg.so` jest odtwarzalny z
  `sources/dxvk-remix`; po przebudowie objaw zniknął.
- **LSan — alokacje zewnętrzne:** bez suppresji LSan raportuje stałe alokacje
  bibliotek zewnętrznych: 1544 B + 31 B w statycznej inicjalizacji
  `libusd_tf.so` (widoczne także w `/dev/null`-owym scenariuszu bez tworzenia
  urządzenia) oraz 456 B na urządzenie w `libcuda.so.1`/`libnvidia-glcore.so`
  podczas `vkCreateDevice` (w 100 cyklach 45 600 B łącznie; normalny RSS ma
  plateau). Suppresje w `tools/native/tests/lsan.supp` obejmują wyłącznie te
  moduły/funkcje zewnętrzne; nie wyciszają kodu runtime. Bez suppresji LSan
  zgłasza dokładnie te 3 pozycje, a test `cycles` pod sanitizerem ma jawnie
  wyłączony próg RSS (`--rss-limit-kb 0`), bo RSS jest zdominowany przez
  shadow/quarantine ASan; stabilność RSS jest mierzona w przebiegu normalnym.

## 4. Regresja renderowania

Skrypt: `tools/native/run_offscreen_regression.sh` (`640×360`, 40 klatek,
`RTX_ENABLE_ASYNC_COMPILATION=0`, `RTX_INTEGRATE_INDIRECT_MODE=1`).

- Wygenerowano 3 obrazy referencyjne:
  - `offscreen-main.png` — SHA-256
    `805a1bb85a87e78dea2dcf8e6341146c3ec765bbb0631df8892379ff33006202`,
  - `offscreen-camera.png` — SHA-256
    `131614e2eae99bcef54fce24f2dab1ba40fdf390b8860c43847d5b6263ef1af2`,
  - `offscreen-lighting.png` — SHA-256
    `24a280cb960a476c6e282f569fb4ab34fb9187d1b80765982f2e1117ebc7d1d8`.
- **20/20 niezależnych przebiegów** głównego renderu dało identyczny SHA-256
  `805a1bb8…` (`REPEATABILITY_OK runs=20`), wszystkie procesy zakończyły się
  rc=0 i bez komunikatu o niezamkniętych obiektach.
- Porównanie z referencją stage III
  (`.data/native/reference-stage3/`): wszystkie 3 obrazy **pixel-identical**
  (`exact=1`, `mean_abs_diff=0.000000`, `max_abs_diff=0`,
  `pct_pixels_gt10=0.0000`). Statystyki:
  - main: `230400/230400` nieczarnych pikseli, średnie RGB
    `156.05,160.70,176.23`, 15910 unikalnych kolorów,
  - camera: `230399/230400` (1 oczekiwany czarny piksel w narożniku — tak samo
    w referencji), średnie RGB `156.30,162.86,178.23`, 13734 kolory,
  - lighting: `230363/230400`, średnie RGB `134.35,131.44,156.33`,
    21549 kolorów.
- Pełny render kontrolny `640×360×40` z `DXVK_ENABLE_VALIDATION_LAYERS=1`
  (`.data/vulkan-validation`): 0 błędów/VUID, SHA-256 identyczny
  `805a1bb8…`; brak nowych błędów walidacji.
- Oryginalne obrazy stage III są zachowane w `.data/native/reference-stage3/`;
  referencyjne kopie nowych obrazów: `docs/reference-runtime/`.
- Wizualnie/strukturalnie zachowane: geometria (4 powierzchnie, 230400
  nieczarnych pikseli), oświetlenie, GI, cienie, odbicia, tekstury (identyczne
  bajty referencji), determinizm i poprawne zamknięcie procesu.

## 5. Regresja Toolkitu i komponentów

Wszystkie sprawdzenia wykonano na tej samej maszynie, bez publikacji poza
katalog projektu.

| Komponent | Sprawdzenie | Wynik |
|---|---|---|
| Toolkit Linux | `tools/build.sh` | `BUILD (RELEASE) SUCCEEDED` (14,35 s) |
| Toolkit headless PL/EN (Storm) | `RTX_REMIX_LANGUAGE=pl/en tools/run-toolkit.sh --headless --/app/renderer/backend=storm` | oba `app ready`, rc=0 |
| Omniverse RTX | `tools/tests/rtx_scene_test.py` (backend=rtx) | `PROBE renderer: rtx`, `rtx RealTimePathTracing`, zrzut 949 KB, rc=0 |
| Pixar Storm | `tools/tests/rtx_scene_test.py` (backend=storm) | `PROBE renderer: pxr`, `HdStormRendererPlugin`, zrzut 137 KB, rc=0 |
| ComfyUI | serwer 127.0.0.1:8190 (0.48.0, 1161 węzłów), `tools/tests/comfyui_connect_test.py` | `state: running connected: True`, 6 workflow, `PROBE PASS` |
| ComfyUI (pełny upstream suite) | `tests-lightspeed.trex.comfyui.core.sh --no-window` | 320 testów: 290 OK, 2 failures + 28 errors — istniejące założenia ścieżek Windows (`C:/...`) i testów DDS/assetów, niezwiązane z commitem milestone; odnotowane bez ukrywania |
| USDG — assety | `tools/tests/usdg_assets_test.py` | 3/3 SHA-256 zgodne (`match: True`), rc=0 |
| USDG — pakiet | `tools/tests/usdg_package_test.py` (backend storm) | format `usdg`, 9 primów, 24 wierzchołki, zrzut 1,77 MB, rc=0 |
| Lokalizacja PL/EN | `tests-lightspeed.l10n.sh --no-window` z aktywnym `glyph_map` i bez env czcionek; `tools/tests/l10n_test.py`; `tools/l10n/audit.py` | 18/18 w obu konfiguracjach, integracja `PROBE PASS` (pl, glyph_map 16), 1575/1575 tekstów (100%) |
| Schematy / viewports | `tests-lightspeed.trex.schemas.sh`, `tests-lightspeed.trex.viewports.shared.widget.sh` | schematy 23/23, viewports 63/63 |
| REST API | `tools/tests/services_probe.py` | `/status` 200 `'OK'`, `openapi.json` 40 tras |
| MCP | `tools/tests/services_probe.py` | `initialize` 200 `RTX Remix MCP Server 4.0.10`, `tools/list` 35 narzędzi |
| Testy POSIX | `tools/native/run_posix_tests.sh` | 155 sprawdzeń, 0 błędów |
| Natywny Runtime | `run_runtime_lifecycle_tests.sh`, `run_offscreen_regression.sh`, `build_runtime_so.sh` | wszystkie PASS; `dlopen(RTLD_NOW): OK`, brak brakujących symboli w raporcie |

Uwagi:

- Testy `lightspeed.l10n` wymagały poprawki testu `test_ui_hook.py`, aby
  porównywał tekst bazowego widgetu przez `_fonts.to_display()`; przy aktywnym
  mapowaniu glifów (normalne środowisko `tools/env.sh`) poprzednia asercja była
  błędna (`Usu© warstw¥` vs `Usuń warstwę`), a sam produkt działa poprawnie.
- Pełny zestaw testów ComfyUI ma zastane błędy przenośności testów (ścieżki
  `C:/...` na Linuksie); nie jest to regresja tego kamienia milowego i nie
  blokuje zweryfikowanej integracji ComfyUI (`PROBE PASS`). Nie maskowano tych
  wyników.

## 6. Powtarzanie kompilacji i testów

```bash
# 1. Natywny runtime (równoległa kompilacja)
NATIVE_BUILD_JOBS=6 tools/native/build_dxvk_native.sh
tools/native/build_offscreen_render.sh
tools/native/build_runtime_so.sh

# 2. Testy cyklu życia (100 cykli + active workers + concurrency)
tools/native/run_runtime_lifecycle_tests.sh

# 3. Regresja renderowania (3 obrazy + 20 przebiegów + walidacja)
tools/native/run_offscreen_regression.sh

# 4. Sanitizery (osobny katalog budowy)
NATIVE_BUILD_DIR="$PWD/.data/native/dxvk-core-san" \
  NATIVE_SANITIZE=address,undefined NATIVE_BUILD_JOBS=4 \
  tools/native/build_dxvk_native.sh
NATIVE_BUILD_DIR="$PWD/.data/native/dxvk-core-san" \
  NATIVE_SANITIZE=address,undefined \
  tools/native/run_runtime_lifecycle_tests.sh

# 5. Testy POSIX
tools/native/run_posix_tests.sh

# 6. Toolkit
tools/build.sh
source tools/env.sh
cd .data/work/toolkit-build/linux-x86_64/release
./tests-lightspeed.trex.schemas.sh --no-window
./tests-lightspeed.l10n.sh --no-window
./tests-lightspeed.trex.viewports.shared.widget.sh --no-window
cd -
RTX_REMIX_LANGUAGE=pl tools/run-toolkit.sh --headless --/app/renderer/backend=storm
RTX_REMIX_LANGUAGE=en tools/run-toolkit.sh --headless --/app/renderer/backend=storm
RTX_VP_OUT="$PWD/.data/native/tests/toolkit-rtx" tools/run-toolkit.sh --headless \
  --/app/renderer/backend=rtx --exec "\"$PWD/tools/tests/rtx_scene_test.py\""
```

## 7. Stan końcowy

- Runtime kompiluje się i przechodzi testy cyklu życia, sanitizerów
  (wyniki uzupełnione poniżej), regresję 20 renderów i walidację Vulkan.
- Tag `native-runtime-milestone-1` utworzony w repozytorium głównym i w
  `sources/dxvk-remix` (oraz w `sources/toolkit-remix` dla poprawki testu
  lokalizacji).
- Materiały NVIDIA pozostają lokalnymi szkicami w
  `docs/upstream-contributions/`; nic nie opublikowano.
- `HdRemix.so` nie jest implementowany.
