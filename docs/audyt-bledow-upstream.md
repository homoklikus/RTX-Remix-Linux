# Audyt pochodzenia błędów wykrytych podczas portu RTX Remix Runtime na Linuksa

**Data audytu:** 2026-12-14  
**Zakres:** analiza błędów A–J z etapu portu natywnego runtime oraz znalezisk
dodatkowych pod kątem pochodzenia (upstream / port / kompilator / konfiguracja /
aplikacja / użycie API).  
**Stan prac:** etap IV i `HdRemix.so` są wstrzymane; runtime nie został
zmieniony podczas tego audytu, poza wcześniej commitowanymi poprawkami portu.
Materiały upstream są szkicami lokalnymi i **nie zostały opublikowane**.

## 0. Repozytoria, baseline i metoda

- Projekt główny: `<project root>`,
  `HEAD = a70b899` (`native: deterministic offscreen RTX render and stage III report`).
- Submoduł `sources/dxvk-remix`: lokalna gałąź `main = 568bbd1`
  (`Linux port: start texture manager and shut down runtime resources cleanly`),
  14 commitów portu ponad baseline upstream.
- Baseline upstream portu:
  `a64c875458d05553cc050b740ca989a930dd0b3b`.
- Aktualny upstream `origin/main` pobrany bez merge/rebase:
  `99ef3236bbb03c2a0ed37c672a0ddbc077dc1545` (2026-12-14).
- Pełna historia upstream: `.data/audit-upstream/upstream.git` (7006 commitów,
  pobrane tagi); dane GitHub API: `.data/audit-upstream/issues.json`
  (82 issue/PR), `releases.json` (pusta lista – oficjalne wydania to tagi
  `remix-*`, m.in. `remix-1.0.0`, `remix-1.3.6`, `remix-1.4.2`, `remix-1.5.2`,
  `remix-1.6.1`).
- Wszystkie pliki źródłowe objęte znaleziskami A–J i znaleziskami dodatkowymi
  są **identyczne** pomiędzy `a64c875` i `99ef323`; różnica
  `a64c875..origin/main` obejmuje tylko 13 niepowiązanych plików (głównie
  shadery i `rtx_light_manager`). Numery linii w raporcie są więc wspólne dla
  obu wersji, o ile nie zaznaczono inaczej.
- Nie aktualizowano automatycznie forka do upstreamu. Historię, autorstwo
  i obecność w tagach sprawdzano przez `git show`, `git log`, `git blame`,
  `git diff` oraz bezpośrednie sprawdzenie zawartości plików w tagach
  (tagi wydawnicze są na osobnych gałęziach release, więc samo
  `git tag --contains` nie jest miarodajne).
- Narzędzia: GCC 14.2.0, Clang 19.1.7, Python 3.13.5, git, wcześniej
  AddressSanitizer, Vulkan Validation Layers i gdb (wyniki w
  `docs/etap-iii.md`). Ograniczenia narzędzi opisano w §4.

## 1. Tabela klasyfikacji

| ID | Obserwacja | Klasyfikacja | Pewność | Status upstream (`a64c875` / `99ef323` / tagi) | Status w porcie | Materiał |
|---|---|---|---|---|---|---|
| **A** | `DxvkRaytracingPipeline::m_isCompiled` niezainicjalizowane (`std::atomic_bool`) | **błąd upstream** (C++17 UB / niedeterminizm) | wysoka dla GCC/Clang C++17; średnia dla MSVC (nieuruchomiony) | obecny w base/current i tagach `1.0.0`–`1.6.1` | naprawiony lokalnie `c2162ad` | `patches/0001`, `issues/issue-01`, `prs/pr-01`, `tests/test_uninitialized_atomics.cpp` |
| **B** | `DxvkStateCache::m_workerCompilingRemixShaders` niezainicjalizowane (`std::atomic<uint32_t>`) | **błąd upstream** (C++17 UB / pomijanie RT) | wysoka | obecny w base/current i tagach `1.0.0`–`1.6.1` | naprawiony lokalnie `d844530` | `patches/0002`, `issues/issue-02`, `prs/pr-01`, `tests/test_uninitialized_atomics.cpp` |
| **C** | `alphaTestType = 0` w C API `remixapi_MaterialInfoOpaqueEXT` | **błąd aplikacji demonstracyjnej** (użycie surowego C API bez domyślnych z C++ wrappera); nie błąd API upstream | wysoka | C API surowe (`remix_c.h:266`), C++ wrapper domyślnie `7` (`remix.h:349`), dokumentacja odsyła do wrappera (`RemixSDK.md:129-133`) | błąd w `d78e907`, naprawiony `a70b899` (`opaque.alphaTestType = 7`) | §2 C; `docs/etap-iii.md` §15.1 |
| **D** | Odwrócona baza kamery LH w narzędziu offscreen | **błąd aplikacji demonstracyjnej** (nasz host); `toRtCamera` upstream poprawny | wysoka | upstream `rtx_remix_api.cpp:547-580` używa poprawnej bazy LH | błąd w `d78e907`/`b889ad6`, naprawiony `a70b899` (`remix_offscreen_render.cpp:493-558`) | §2 D; `docs/etap-iii.md` §15.2 |
| **E** | `-Denable_rtxio=false` nie kompiluje się i nie startuje menedżera tekstur | **błąd upstream** (konfiguracja kompilacji / brakujące guardy) | wysoka (analiza źródeł + działający port bez RTXIO) | obecny w base/current i tagach `1.0.0`–`1.6.1` | naprawiany lokalnie `8c452c9` (guardy) i `568bbd1` (`startAsync`) | `patches/0003`, `issues/issue-03`, `prs/pr-02` |
| **F** | UAF w `Metrics::ShaderCompileScope` przy zamykaniu | **błąd naszego hosta / cyklu życia portu**, nie błąd upstream; UAF był objawem, nie przyczyną | wysoka (ASan + kod) | upstream `D3D9DeviceEx::~D3D9DeviceEx` (`d3d9_device.cpp:164-175`) woła `waitForIdle()` + `onDestroy()`; `DxvkDevice::~DxvkDevice` zatrzymuje workery | naprawione lokalnie `d844530`/`568bbd1` (`shutdownNativeRuntime`) | §2 F; `docs/etap-iii.md` §14.2 |
| **G** | `AssetDataManager::~AssetDataManager` używa zniszczonego `FileWatch` | **błąd upstream** (kolejność niszczenia statycznych singletonów) | wysoka (gdb + test) | obecny w base/current; źródło w tagach `1.4.2`–`1.6.1`; wprowadzony w `3aed5482` | naprawiony lokalnie: obejście `568bbd1`, następnie bezwarunkowo `8d46214` (patch 0004) | `patches/0004`, `issues/issue-04`, `prs/pr-03`, `tests/test_singleton_destruction_order.cpp` |
| **H** | `RtxTextureManager` async runner trzyma `Rc<DxvkDevice>` – cykl i wyciek urządzenia | **błąd upstream** | wysoka (kod + log `[N] common device objects`) | obecny w base/current i tagach `1.0.0`–`1.6.1`; `e1b727c9`; `9c9097e0` naprawił tylko hang, nie cykl | naprawiony lokalnie `568bbd1` | `patches/0005`, `issues/issue-05`, `prs/pr-04` |
| **I.1** | D3D9 nie włącza `vulkan11Features.shaderDrawParameters` | **błąd upstream** (brakująca cecha Vulkan wymagana przez shadery Remix) | wysoka (skan SPIR-V + VUID) | obecny w base/current i tagach `1.0.0`–`1.6.1` | poprawka upstream zastosowana lokalnie `b2b8260`; D3D9 nie jest budowany/uruchamiany na Linuksie (weryfikacja statyczna); ścieżka natywna ma helper `8ea189e` | `patches/0006`, `issues/issue-06`, `prs/pr-05`, `tests/scan_shader_capability.py` |
| **I.2** | D3D11 odwołuje się do nieistniejącego `enabled.shaderDrawParameters` | **błąd upstream** (błąd kompilacji po zmianie struktury cech) | wysoka (analiza struktury/źródeł) | obecny w base/current i tagach `1.0.0`–`1.6.1` | poprawiony lokalnie `3d657ea`; D3D11 nie jest budowany na Linuksie (weryfikacja statyczna) | `patches/0007`, `issues/issue-07`, `prs/pr-05` |
| **I.3** | Rozszerzenie SER włączone bez `VkPhysicalDeviceRayTracingInvocationReorderFeaturesNV` | **błąd upstream** (naruszenie specyfikacji Vulkan) | wysoka | obecny w base/current i tagach `1.0.0`–`1.6.1`; wprowadzony w `98314db1` | docelowo `9dd6721` (`DxvkDeviceFeatures`; zastąpiło tymczasowe `8ea189e`); zweryfikowane na Linuksie logami SER i walidacją | `patches/0008`, `issues/issue-08`, `prs/pr-05` |
| **I.4** | Puste `DxvkDeviceFeatures` w ścieżce offscreen/API | **błąd naszego hosta** (nie ustawialiśmy cech wymaganych przez Remix), nie błąd upstream | wysoka (VUID + kod) | upstream `D3D9DeviceEx::GetDeviceFeatures` jest wzorcem; brak cech w naszej ścieżce natywnej | naprawione lokalnie `8ea189e` (`createNativeDeviceFeatures`) | §2 I.4; `docs/etap-iii.md` §15.4 |
| **J** | Tablica rozszerzeń `std::array<DxvkExt*, 43>` ma 3 puste wpisy bez `_WIN64`; `DxvkNameSet::enableExtensions` dereferencjuje `nullptr` | **błąd upstream** (przenośność / ukryta pułapka preprocesora; na oficjalnym Windows x64 `_WIN64` jest zdefiniowane) | wysoka (kod + test) | obecny w base/current i tagach `1.0.0`–`1.6.1` | naprawiony lokalnie `7377f2c` (vector + guard x86_64) | `patches/0011`, `issues/issue-11`, `prs/pr-07`, `tests/test_extension_array_null.cpp` |
| **K** | `WorkerThreadPool::m_numTasks` niezainicjalizowane (`std::atomic_uint32_t`) | **błąd upstream** (analogiczny do A/B) | wysoka (test na nagłówku in-tree) | obecny w base/current i tagach `1.0.0`–`1.6.1`; wprowadzony w `98314db1` | naprawiony lokalnie `30c646d`; test in-tree `EXPECT_FIXED=1` przechodzi | `patches/0009`, `issues/issue-09`, `prs/pr-01`, `tests/test_threadpool_num_tasks.cpp` |
| **L** | `sizeof type` bez nawiasów (rozszerzenie MSVC) w 7 plikach | **błąd upstream** (przenośność kompilacji GCC/Clang) | wysoka | obecny w base/current; nagłówek publiczny od `178d48f1` (`1.5.0`+), wewnętrzne już w `1.0.0`+ | naprawione lokalnie: wewnętrzne `8c452c9` i późniejsze, publiczny nagłówek + Bridge `86fc7bb` | `patches/0010`, `issues/issue-10`, `prs/pr-06` |
| **M** | `rtx_generation_array.h` `T{}` | zmiana defensywna kompilatora, **nie potwierdzony błąd** przy obecnych typach | niska (brak reprodukcji) | nie zaklasyfikowano jako błąd | lokalna zmiana `7377f2c` | §3 |
| **N** | `g_shutdownDevices` w `shutdownNativeRuntime` trzyma surowe wskaźniki na stałe | **błąd naszego portu / ryzyko** | średnia/wysoka (analiza kodu; reuse adresu) | nie dotyczy upstream | naprawione lokalnie `83f9192`: `std::once_flag` na `DxvkDevice` + metoda `shutdownNativeRuntime()`; testy 100 cykli/13 reuse/8 wątków/aktywne watki | §2 F.4 |

**Legenda klasyfikacji:** *błąd upstream* = wada w kodzie NVIDIA obecna w
`a64c875`/`99ef323` i tagach; *błąd portu/hosta* = nasz kod lub nasze
niepełne odtworzenie cyklu życia/API; *błąd aplikacji* = błąd w narzędziu
demonstracyjnym poza runtime; *konfiguracja/kompilator* = problem ujawniany
przez opcję budowania lub inne narzędzie.

## 2. Szczegóły A–J

### A. Niezainicjalizowany `DxvkRaytracingPipeline::m_isCompiled`

- **Lokalizacja (base = current):** `src/dxvk/dxvk_raytracing.h:187`
  (`std::atomic_bool m_isCompiled;`), konstruktor
  `src/dxvk/dxvk_raytracing.cpp:154-161`, użycia
  `dxvk_raytracing.cpp:174,194,204`.
- **Historia:** pole i konstruktor pochodzą z `98314db1` (2023-04-05,
  „RTX Remix!”). Obecne bez zmian w `a64c875`, `99ef323` oraz przez bezpośrednie
  sprawdzenie pliku w tagach `remix-1.0.0`, `1.3.6`, `1.4.2`, `1.5.2`, `1.6.1`.
  Brak naprawy w historii upstream do `99ef323`.
- **Przyczyna:** projekt buduje z C++17 (`meson.build:27`). W C++17 domyślny
  konstruktor `std::atomic` nie inicjalizuje wartości; dopiero C++20
  value-initializuje atomiki. Konstruktor pomija `m_isCompiled`, a nie ma
  inicjalizatora w klasie. `getPipelineHandle()` ma szybką ścieżkę:
  ```cpp
  if (m_isCompiled) return m_pipeline;
  ```
  przypadkowa niezerowa wartość zwraca `VK_NULL_HANDLE` i pomija
  `compilePipeline()` (który również sprawdza `if (!m_isCompiled)`).
- **Skutki i warunki:** zależnie od zawartości pamięci (alokator, układ
  wariantów shaderów, debug heap) pipeline ray tracingu może nigdy nie zostać
  skompilowany; w naszym porcie objawiało się to ~50% przebiegów z zerowym
  oświetleniem pośrednim (GI/odbicia/cień), przy poprawnym świetle bezpośrednim.
  W buildzie z wyzerowaną pamięcią błąd jest utajony.
- **Oryginał / port / poprawka:** upstream ma wadę; lokalnie `c2162ad` dodaje
  `: m_isCompiled(false)` w konstruktorze. Proponowany patch upstream:
  `upstream-contributions/patches/0001-dxvk-raytracing-initialize-m_isCompiled.patch`
  (identyczna zmiana, bezpieczna dla MSVC).
- **Dowody / test:** `test_uninitialized_atomics.cpp` na GCC 14.2 i Clang 19
  z `-std=c++17` daje `atomic_bool=1` i `pipeline fast path returns null
  without compiling=yes` (rc=1); dla `-std=c++20` daje `0` (rc=0, kontrola).
  MSVC nie był dostępny; reguła języka C++17 dotyczy też MSVC w trybie
  `c++17`/`vc++17` (`meson.build:150-164`).
- **Pewność:** wysoka dla GCC/Clang i standardu; średnia dla konkretnego
  zachowania MSVC (nie wykonano).
- **Status upstream:** obecny w base/current i wszystkich sprawdzonych tagach.
- **Rekomendacje:** zgłosić jako `issues/issue-01...`, patch `0001`; nie
  polegać na zerowaniu alokatora.

### B. Niezainicjalizowany `DxvkStateCache::m_workerCompilingRemixShaders`

- **Lokalizacja:** `src/dxvk/dxvk_state_cache.h:188`,
  konstruktor `src/dxvk/dxvk_state_cache.cpp:173-179`,
  getter `dxvk_state_cache.h:128-130`, użycie
  `rtx_render/rtx_context.cpp:536,637`.
- **Historia:** wprowadzone w `e1b727c9` (2025-03-05,
  „Remix update 03/2025”); obecne w base/current i tagach
  `remix-1.0.0`–`remix-1.6.1`.
- **Przyczyna:** `std::atomic<uint32_t>` bez inicjalizatora w klasie i bez
  zapisu w konstruktorze; C++17 pozostawia nieokreśloną wartość.
  `RtxContext::injectRTX` liczy:
  ```cpp
  asyncShaderCompilationActive =
      RtxOptions::Shader::enableAsyncCompilation() &&
      common->pipelineManager().remixShaderCompilationCount() > 0;
  ```
  i przy `asyncShaderCompilationActive` pomija całą ścieżkę ray tracingu
  (`if (... && !asyncShaderCompilationActive)`), ustawia throttle 33 ms oraz
  wpływa na HUD/test-trace.
- **Skutki:** śmieciowa wartość ≠ 0 blokuje ray tracing na zawsze (mimo
  zakończonej kompilacji shaderów) i zmienia zachowanie prezentacji.
- **Oryginał / port / poprawka:** upstream wada; lokalnie `d844530` zmienia na
  `{0}`; patch upstream `0002-dxvk-state-cache-initialize-remix-shader-counter.patch`.
- **Dowody / test:** `test_uninitialized_atomics.cpp` na C++17 daje
  `atomic<uint32_t>=3452816845` (rc=1), C++20 `0` (rc=0). W porcie
  AddressSanitizer i obserwacja logów potwierdziły pomijanie RT przed `d844530`
  (`docs/etap-iii.md` §14.2).
- **Pewność:** wysoka (GCC/Clang); dla MSVC jak w A – nieuruchomiony.
- **Status upstream:** obecny w base/current i tagach.
- **Rekomendacje:** patch `0002`; połączyć z A i K w PR `pr-01`.

### C. `alphaTestType` w C API (`MaterialInfoOpaqueEXT`)

- **Lokalizacja:** `public/include/remix/remix_c.h:266` (surowe pole `int
  alphaTestType` w strukturze C), `public/include/remix/remix.h:349`
  (konstruktor C++ `MaterialInfoOpaqueEXT`: `alphaTestType = 7`),
  `documentation/RemixSDK.md:129-133` (dokumentacja odsyła po wartości domyślne
  do konstruktorów C++ w `remix.h`).
- **Historia:** domyślne wartości C++ wrappera dodane w `0801e8003`; pole C API
  jest surowe z założenia (brak konstruktorów w C).
- **Przyczyna błędu w naszym narzędziu:** `tools/native/remix_offscreen_render.cpp`
  w `d78e907` tworzył `remixapi_MaterialInfoOpaqueEXT opaque = {}` przez C API,
  bez ustawienia `alphaTestType`, więc otrzymywał `0`
  (`VK_COMPARE_OP_NEVER`) i alpha test odrzucał każde trafienie promienia.
  Poprawka w `a70b899` (`remix_offscreen_render.cpp:440-448`):
  `opaque.alphaTestType = 7` (`VK_COMPARE_OP_ALWAYS`).
- **Klasyfikacja:** **błąd aplikacji demonstracyjnej** (nasz host), nie błąd
  NVIDIA. C API nie ma obowiązku wypełniania pól za użytkownika; dokumentacja
  wskazuje C++ wrapper. Ewentualna sugestia upstream to wyłącznie dokumentacja
  (podkreślenie różnicy C vs C++), nie patch funkcjonalny.
- **Dowody:** `docs/etap-iii.md` §15.1; kod `a70b899`; oficjalna ścieżka C++
  ustawia `7`.
- **Pewność:** wysoka.
- **Status upstream:** brak błędu; nie tworzyć patcha.

### D. Baza kamery w układzie lewoskrętnym (`SetupCamera`)

- **Lokalizacja:** upstream `src/dxvk/rtx_render/rtx_remix_api.cpp:547-580`
  (`convert::toRtCamera`), nasze narzędzie
  `tools/native/remix_offscreen_render.cpp:493-558` (`setupCamera`).
- **Przyczyna:** w układzie Remix/D3D9 (X w prawo, Y w górę, Z w głąb)
  poprawna baza to `right = up × forward`, `up = forward × right`.
  Nasze narzędzie w `d78e907` miało błędne `right = (-fz, 0, fx)`, a `b889ad6`
  również błędną bazę macierzy. Odwrócona orientacja dawała odbicie lustrzane;
  Remix wykrywał mirror transform, ustawiał
  `VK_GEOMETRY_INSTANCE_TRIANGLE_FLIP_FACING_BIT_KHR`, a culling usuwał
  geometrię. Poprawka w `a70b899` (`remix_offscreen_render.cpp:511-558`)
  używa `right = up × forward`, `up = forward × right`.
- **Oryginał / port:** oryginalny `toRtCamera` przyjmuje gotowe `right/up/forward`
  z `remixapi_CameraInfoParameterizedEXT` i buduje macierz
  `worldToView = inverse(newViewToWorld)` poprawnie; to nasze narzędzie
  generowało złe wektory.
- **Klasyfikacja:** **błąd aplikacji demonstracyjnej** (nasz host), nie błąd
  upstream.
- **Dowody:** `docs/etap-iii.md` §15.2; porównanie z kodem upstream
  `rtx_remix_api.cpp:547-580`; działający render po `a70b899`.
- **Pewność:** wysoka.
- **Status upstream:** brak błędu; nie tworzyć patcha.

### E. `-Denable_rtxio=false` — błąd kompilacji i brak startu menedżera tekstur

- **Lokalizacja:** `src/dxvk/rtx_render/rtx_initializer.cpp:72-79,117-143`;
  `src/dxvk/rtx_render/rtx_texture_manager.cpp:608-808` (definicja
  `AsyncRunner_RTXIO` pod `#ifdef WITH_RTXIO`), `942-970` (konstruktor,
  `startAsync`, destruktor), `1010-1017` (`scheduleTextureLoad`),
  `1045-1050` (`submitTexturesToDeviceLocal`); opcje:
  `meson_options.txt:55`, `meson.build:77,114-117`.
- **Historia:** stan obecny już w `e1b727c9` (2025-03-05); obecny w
  base/current i tagach `1.0.0`–`1.6.1`.
- **Przyczyna:**
  1. `DxvkObjects* pCommon = m_device->getCommon();` jest **wewnątrz**
     `#ifdef WITH_RTXIO`, ale `pCommon` jest używane w liniach 117–143 poza
     guardem → błąd kompilacji przy `enable_rtxio=false`.
  2. `AsyncRunner_RTXIO` jest zdefiniowany tylko przy `WITH_RTXIO`, a
     `startAsync()` (`new AsyncRunner_RTXIO`), destruktor (`delete`), ścieżki
     `queueAdd`/`syncPoint`/`finalizeReadyRtxioTextures` odwołują się do niego
     bezwarunkowo → dalsze błędy kompilacji (niepełny typ).
  3. Po przeniesieniu tylko deklaracji `pCommon`: `startAsync()` nadal jest
     w `#ifdef WITH_RTXIO`, więc przy wyłączonym RTXIO żaden runner nie
     powstaje. `scheduleTextureLoad()` zostawia tekstury w
     `kQueuedForUpload`, a gałąź `else assert(0)` się uruchamia; asset (dome,
     materiały) nie trafia do pamięci GPU.
- **Oryginał / port / poprawka:** to błąd upstream w konfiguracji opcją
  oficjalnie udostępnioną w Meson. Lokalny port naprawiał to dwuetapowo:
  `8c452c9` dodał guardy `WITH_RTXIO` w menedżerze tekstur (i przeniósł
  `pCommon`), a `568bbd1` przeniósł `startAsync()` poza guard. Patch upstream
  `0003-rtx-initializer-support-enable_rtxio-false.patch` łączy oba elementy.
- **Dowody:** analiza preprocesora i działający port z wyłączonym RTXIO;
  nie uruchomiono pełnego buildu Meson upstream z `enable_rtxio=false` na
  Windows (brak środowiska/WinSDK), więc pewność oparta na źródłach i porcie.
- **Pewność:** wysoka.
- **Status upstream:** obecny w base/current i tagach.
- **Rekomendacje:** patch `0003`; dodać `enable_rtxio=false` do macierzy CI.

### F. UAF w `Metrics::ShaderCompileScope` — błąd cyklu życia naszego hosta, nie upstream

- **Lokalizacja:** `src/util/log/metrics.cpp:220-274`
  (`Metrics::ShaderCompileScope::state()`, konstruktor/destruktor);
  upstream `src/d3d9/d3d9_device.cpp:164-175`
  (`D3D9DeviceEx::~D3D9DeviceEx`: `waitForIdle()` +
  `getCommon()->onDestroy()`), `src/dxvk/dxvk_device.cpp:139-168`
  (`DxvkDevice::~DxvkDevice`: m.in. `stopWorkerThreads()`).
- **Przyczyna:** AddressSanitizer wskazał `heap-use-after-free` w
  `std::unordered_map` `Metrics::ShaderCompileScope`, gdy statyk procesu był
  niszczony, a wątki kompilacji shaderów nadal działały. `Metrics` nie ma
  błędu – to cykl życia urządzenia w naszym hoście: natywny renderer/port nie
  wykonywał przed zwolnieniem `Rc<DxvkDevice>` odpowiednika
  `D3D9DeviceEx::~D3D9DeviceEx` (`waitForIdle()` + `onDestroy()`). Zachowane
  konteksty (`GeometryInitializer`, `GeometryUtils`, itp.) utrzymywały licznik
  referencji urządzenia, więc `DxvkDevice` i jego wątki żyły dłużej niż statyki
  procesu.
- **Skutki:** crash/UAF przy zamykaniu, niedeterministyczne zakończenie procesu;
  nie było to błędne użycie `Metrics` przez kod Remix.
- **Oryginał / port / poprawka:** na Windows oryginalna destrukcja D3D9 robi
  `waitForIdle()` + `getCommon()->onDestroy()`. Lokalnie `d844530` dodał
  `shutdownNativeRuntime()` (`dxvk_native_runtime.cpp`) wykonujące
  idempotentnie `waitForIdle()` + `onDestroy()` i wywoływane przez sondę
  urządzenia oraz renderer offscreen; `568bbd1` dodał `m_textureManager->onDestroy()`.
  Wcześniejszy ASan raport i opis są w `docs/etap-iii.md` §14.2.
- **F.4 Ryzyko pozostałe w naszym porcie (N):** w stanie audytu
  `shutdownNativeRuntime` używało statycznego
  `std::unordered_set<const DxvkDevice*> g_shutdownDevices` i nigdy nie usuwało
  wpisów. Jeśli alokator ponownie użył adresu po zniszczeniu urządzenia, nowa
  instancja mogła zostać uznana za już zamkniętą i pominąć
  `waitForIdle()/onDestroy()` (ponowny UAF/wyciek). To był **błąd naszego
  portu**, nie upstream. **Stan po wdrożeniu (commit `83f9192`):** rejestr
  zastąpiono członkiem `std::once_flag m_nativeRuntimeShutdownOnce` w
  `DxvkDevice` i metodą `DxvkDevice::shutdownNativeRuntime()`; stan jest
  związany z cyklem życia obiektu, a `std::call_once` zapewnia idempotencję i
  bezpieczeństwo równoległe. Testy cyklu życia objęły 100 cykli (13 ponownych
  użyć adresu), 8 równoległych wywołań, wielokrotne zamykanie i aktywne watki
  (szczegóły: `docs/native-runtime-milestone-1.md`).
- **Dowody:** raport ASan z `docs/etap-iii.md` §14.2 (commit `d844530`);
  po poprawce ASan nie zgłaszał błędów, zamykanie deterministyczne; kod
  `d3d9_device.cpp:164-175` i `dxvk_device.cpp:139-168`.
- **Pewność:** wysoka (ASan + kod); dla N średnia/wysoka na podstawie analizy,
  brak osobnego testu reprodukcji adresu.
- **Status upstream:** brak błędu upstream w `Metrics`; nie tworzyć patcha dla
  `Metrics`. (Ewentualna przyszła poprawa odporności `Metrics` na statyki nie
  jest konieczna do usunięcia przyczyny.)
- **Rekomendacje:** pozostawić poprawkę portu; naprawić N w porcie; nie zgłaszać
  jako błędu NVIDIA.

### G. Kolejność niszczenia `AssetDataManager` / `FileWatch`

- **Lokalizacja:** `src/dxvk/rtx_render/rtx_asset_data_manager.cpp:657-662`
  (`AssetDataManager` konstruktor pusty, destruktor woła
  `FileWatch::get().removeAllWatchDirs()`); `rtx_file_watch.cpp:567-570`
  (`~FileWatch` blokuje `m_mutex`), `630-636` (`removeAllWatchDirs` blokuje
  `m_mutex` i używa `m_impl`); `src/util/util_singleton.h:29-46`
  (`Singleton<T>` trzyma surowy `static T* g_ptr` bez zerowania po destrukcji).
- **Historia:** `FileWatch` wprowadzony w `3aed5482` (2026-01-09,
  `[REMIX-4876]` hot reload). Sprawdzenie zawartości plików w tagach:
  problem obecny w `remix-1.4.2`, `1.5.0`, `1.5.1`, `1.5.2`, `1.6.0`, `1.6.1`
  i `origin/main`; w `remix-1.0.0` i `1.3.6` brak `FileWatch::removeAllWatchDirs`
  w destruktorze (starszy kod). Tagi release są na odgałęzieniach, więc
  sprawdzano bezpośrednio treść pliku w tagu.
- **Przyczyna:** gdb w porcie potwierdził kolejność konstrukcji:
  `DxvkObjects -> SceneManager -> AssetReplacer -> ModManager ->
  AssetDataManager`, a `FileWatch` powstaje później przez `setSearchPaths()` /
  `RtxTextureManager::RtxTextureManager` (`FileWatch::get().setTextureManager(this)`).
  Statyczne obiekty są niszczone w odwrotnej kolejności, więc przy wyjściu
  `FileWatch` jest już zniszczony, gdy `~AssetDataManager` woła
  `FileWatch::get().removeAllWatchDirs()`. `Singleton::get()` zwraca wiszący
  `g_ptr`, a `std::mutex` w zniszczonym obiekcie jest blokowany (UB: zawieszenie
  lub crash; w porcie objawiało się zawieszeniem w `pthread_mutex_lock`).
- **Skutki i warunki:** dotyczy każdego wyjścia procesu, w którym
  `AssetDataManager` i `FileWatch` są tworzone w tej kolejności; w porcie
  deterministycznie powodowało zawieszenie zamykania.
- **Oryginał / port / poprawka:** upstream ma błąd. W stanie audytu lokalne
  obejście `568bbd1` w konstruktorze `AssetDataManager` miało `#ifndef _WIN32`
  i `(void) FileWatch::get();`. Patch upstream
  `0004-rtx-asset-data-manager-filewatch-destruction-order.patch` robi to
  **bezwarunkowo** (nie tylko Linux), bo kolejność zależy od wywołań, nie od
  systemu operacyjnego. **Stan po wdrożeniu:** lokalnie usunięto warunek
  platformowy w commicie `8d46214`, wdrażając wersję bezwarunkową.
- **Dowody / test:** `test_singleton_destruction_order.cpp` bez `FIX_ORDER`
  wypisuje `USE-AFTER-DESTRUCTION` i kończy się `SIGABRT` (rc=134); z
  `-DFIX_ORDER` kończy się rc=0. W porcie gdb wskazał powyższą kolejność;
  `docs/etap-iii.md` §15.6.
- **Pewność:** wysoka (gdb + reprodukcja modelu).
- **Status upstream:** obecny w base/current i tagach `1.4.2`–`1.6.1`;
  brak naprawy do `99ef323`.
- **Rekomendacje:** patch `0004`; rozważyć w upstream także bezpieczniejszy
  `Singleton` (zerowanie `g_ptr` / `no_destroy`), ale minimalny patch to
  wcześniejsza konstrukcja `FileWatch`.

### H. Cykl `Rc<DxvkDevice>` w menedżerze tekstur (`AsyncRunner` / `AsyncRunner_RTXIO`)

- **Lokalizacja:** `rtx_render/rtx_texture_manager.cpp:958-964`
  (`startAsync()` tworzy `AsyncRunner` lub `AsyncRunner_RTXIO`),
  `421-472` (`AsyncRunner` ma `DxvkStagingBuffer m_synchronousAlloc` w linii
  472; konstruktor linia 427), `618-640,794` (`AsyncRunner_RTXIO` ma
  `Rc<DxvkDevice> m_device`), `src/dxvk/dxvk_staging.h:54`
  (`DxvkStagingBuffer` ma `Rc<DxvkDevice> m_device`),
  `src/dxvk/dxvk_device.cpp:605-627` (`DxvkObjects::onDestroy()` nie wywołuje
  `RtxTextureManager::onDestroy()`).
- **Historia:** cykl wprowadzony z `e1b727c9` (2025-03-05); obecny w
  base/current i tagach `1.0.0`–`1.6.1`. Upstream `9c9097e0` (2026-09-17,
  „Fix shutdown hang in texture streaming async worker”) naprawił zawieszenie
  w `~AsyncRunner` (budzenie waitu backpressure), ale nadal nie zatrzymuje
  runnerów w `DxvkObjects::onDestroy()`, więc cykl referencji i wyciek
  `DxvkDevice` pozostają.
- **Przyczyna i skutki:** `RtxTextureManager` ma wskaźniki do runnerów, ale
  `DxvkObjects::onDestroy()` nie niszczy ich przed zniszczeniem urządzenia.
  `AsyncRunner`/`AsyncRunner_RTXIO` trzymają `Rc<DxvkDevice>`, więc licznik
  referencji nigdy nie spada do zera w wyniku `onDestroy()`. W porcie
  obserwowano `[46] common device objects were not disposed of` oraz wątki
  żyjące po statykach (powiązane z F). Może też wystąpić zawieszenie przy
  wyjściu (upstream łatał część tego w `9c9097e0`).
- **Oryginał / port / poprawka:** to błąd upstream; lokalnie `568bbd1` dodał
  `RtxTextureManager::onDestroy()` (usunięcie i wyzerowanie obu runnerów,
  `WITH_RTXIO` dla RTXIO) oraz wywołanie `m_textureManager->onDestroy()` w
  `DxvkObjects::onDestroy()` przed denoiserami; destruktor `~RtxTextureManager`
  woła to samo. Patch upstream
  `0005-rtx-texture-manager-stop-async-runners-on-destroy.patch` odtwarza to
  zachowanie. W patchu `0005` metoda `onDestroy()` jest wstawiona po
  `processManagedTextureState`, aby dała się niezależnie nakładać z patchem
  `0003` (kolejność `0003` → `0005` zweryfikowana).
- **Dowody:** analiza pól/konstruktorów, log `[N] common device objects were
  not disposed of` w porcie przed `568bbd1`, test zamykania po poprawce
  (poniżej §4). Oryginalny `DxvkDevice::~DxvkDevice` zatrzymuje tylko
  `pipelineManager().stopWorkerThreads()`, nie tekstury.
- **Pewność:** wysoka.
- **Status upstream:** obecny w base/current i tagach; `9c9097e0` to częściowa
  poprawka innego objawu, nie zamyka cyklu.
- **Rekomendacje:** patch `0005`; ewentualnie w PR wspomnieć, że uzupełnia
  `9c9097e0` o zwolnienie cyklu urządzenia.

### I. Cechy Vulkan / `shaderDrawParameters` / SER / puste features

#### I.1 D3D9: brak `shaderDrawParameters`

- **Lokalizacja:** `src/d3d9/d3d9_device.cpp:4311-4388`
  (`D3D9DeviceEx::GetDeviceFeatures`, brak ustawienia
  `enabled.vulkan11Features.shaderDrawParameters`); pNext chain w
  `src/dxvk/dxvk_adapter.cpp:547-548`; walidacja cech w
  `dxvk_adapter.cpp:301-302`.
- **Historia:** obecne już w `98314db1`; w base/current i tagach
  `1.0.0`–`1.6.1`.
- **Przyczyna:** D3D9 ustawia wiele pól `DxvkDeviceFeatures`, ale nie
  `vulkan11Features.shaderDrawParameters`. Trzy skompilowane shadery RTX
  vertex deklarują `CapabilityDrawParameters` (4427):
  `dust_particles_vertex.spv`, `sky_dome_raster_vertex.spv`,
  `sky_mesh_projected_vertex.spv` (używane przez `RtxSkyCompositor` /
  `rasterizeSky`). Walidacja zgłasza `VUID-VkShaderModuleCreateInfo-pCode-08740`.
- **Skutki:** niezgodność walidacji Vulkan i potencjalne uszkodzenie/niedostępne
  `gl_BaseVertex`/`gl_BaseInstance` w shaderach nieba/cząsteczek na ścieżce
  D3D9; nasza ścieżka natywna omija to przez `createNativeDeviceFeatures`
  (I.4). **Stan po wdrożeniu:** patch `0006` zastosowano lokalnie w commicie
  `b2b8260`; D3D9 nie jest budowany ani uruchamiany w natywnym harnessie
  linuksowym, więc ta poprawka pozostaje zweryfikowana statycznie.
- **Poprawka:** patch
  `0006-d3d9-enable-shader-draw-parameters.patch`: dodaje
  `enabled.vulkan11Features.shaderDrawParameters = VK_TRUE;`.
- **Dowody:** `tests/scan_shader_capability.py` (3 pliki SPV) +
  `VUID-VkShaderModuleCreateInfo-pCode-08740` z walidacji w
  `docs/etap-iii.md` §15.4.
- **Pewność:** wysoka; **status upstream:** obecny w base/current/tagach.

#### I.2 D3D11: nieistniejące pole `enabled.shaderDrawParameters`

- **Lokalizacja:** `src/d3d11/d3d11_device.cpp:1919-2002`, linia 1930:
  `enabled.shaderDrawParameters.shaderDrawParameters = VK_TRUE;`;
  struktura `DxvkDeviceFeatures` w `src/dxvk/dxvk_device_info.h:41-64`
  nie ma pola `shaderDrawParameters` (jest tylko w
  `vulkan11Features`).
- **Historia:** błąd obecny w `a64c875`, `99ef323` i tagach
  `1.0.0`–`1.6.1`; pole `shaderDrawParameters` istnieje wyłącznie w
  `VkPhysicalDeviceVulkan11Features`, a linia odwołuje się do nieistniejącego
  pola w `DxvkDeviceFeatures`.
- **Skutki:** konfiguracja `-Denable_d3d11=true` nie kompiluje się
  (`no member named 'shaderDrawParameters'`); domyślny build D3D9 tego nie
  wykrywa. **Stan po wdrożeniu:** poprawione lokalnie w commicie `3d657ea`;
  D3D11 nie jest budowany w natywnym buildzie linuksowym, więc weryfikacja
  pozostaje statyczna.
- **Poprawka:** patch
  `0007-d3d11-fix-shader-draw-parameters-feature-field.patch` zmienia linię na
  `enabled.vulkan11Features.shaderDrawParameters = VK_TRUE;`.
- **Dowody:** analiza struktury i linii; **pewność:** wysoka;
  **status upstream:** obecny w base/current/tagach.

#### I.3 SER: rozszerzenie bez wymaganej cechy Vulkan

- **Lokalizacja:** `src/dxvk/dxvk_adapter.cpp:390` (lista rozszerzeń zawiera
  `nvRayTracingInvocationReorder`), `1129-1132` (query properties),
  `1156-1238` (`queryDeviceFeatures` bez `VkPhysicalDeviceRayTracingInvocationReorderFeaturesNV`),
  `539-640` (`createDevice` bez chainingu tej struktury),
  `src/dxvk/rtx_render/rtx_context.cpp:1736-1754` (runtime włącza SER na
  podstawie obecności rozszerzenia i properties, bez sprawdzenia cechy).
- **Historia:** obecne w `98314db1`/base/current/tagach `1.0.0`–`1.6.1`.
  Upstream PR #120 dotyczył jedynie jawnego capability SER przy kompilacji
  shaderów, nie włączania cechy urządzenia Vulkan.
- **Skutki:** rozszerzenie jest włączone w `VkDeviceCreateInfo`, ale
  `rayTracingInvocationReorder = VK_FALSE`; shadery z `HitObject`/`ReorderThread`
  naruszają specyfikację Vulkan (feature not enabled) i SER nie działa
  poprawnie.
- **Oryginał / port / poprawka:** upstream wada; lokalnie `8ea189e` dodał
  doraźny query i chaining w `dxvk_adapter.cpp` (`nvInvocationReorderFeatures`
  lokalna zmienna). Docelowy patch upstream
  `0008-dxvk-enable-ray-tracing-invocation-reorder-feature.patch` dodaje pole
  `nvRayTracingInvocationReorder` do `DxvkDeviceFeatures`, query w
  `queryDeviceFeatures()`, kopiowanie cechy i chaining w `createDevice()`.
  Jest to czystsze i zgodne ze stylem DXVK.
- **Dowody:** kod i logika `rtx_context.cpp`; walidacja Vulkan / analiza
  specyfikacji; **pewność:** wysoka; **status upstream:** obecny.
- **Uwaga:** warunkowe `#ifdef _WIN64` wokół pNext dla acceleration structure/
  ray query (`dxvk_adapter.cpp:553-563`) to osobny problem przenośności,
  naprawiony lokalnie w `8ea189e` przez `#if defined(_WIN64) || defined(__x86_64__)`;
  opisany przy J/§3.

#### I.4 Puste `DxvkDeviceFeatures` w naszej ścieżce natywnej — błąd hosta

- **Lokalizacja:** nasz `src/dxvk/dxvk_native_runtime.cpp:17-81`
  (`createNativeDeviceFeatures`, helper lokalny), `tools/native/...`;
  wzorzec upstream `D3D9DeviceEx::GetDeviceFeatures`
  (`src/d3d9/d3d9_device.cpp:4311-4388`).
- **Przyczyna:** początkowa ścieżka offscreen tworzyła
  `DxvkDeviceFeatures features = {}` i nie ustawiała cech, które na Windows
  zapewnia D3D9 (`shaderOutputViewportIndex`, `shaderOutputLayer`,
  `imageCubeArray`, `hostQueryReset`, `nullDescriptor`,
  `shaderDrawParameters`, `independentBlend` itd.). Walidacja zgłaszała VUID
  (m.in. `shaderDrawParameters`), mimo że D3D9 upstream ma osobny błąd I.1.
- **Klasyfikacja:** **błąd naszego hosta / użycia API**, nie błąd upstream.
  Poprawka lokalna `8ea189e` dodaje `createNativeDeviceFeatures()` i używa go
  w sondzie i rendererze; walidacja po zmianach nie zgłasza błędów/VUID
  (`docs/etap-iii.md` §15.4).
- **Pewność:** wysoka; **status upstream:** brak patcha; nie zgłaszać jako
  bug NVIDIA (poza I.1/I.2/I.3, które są niezależnymi wadami kodu D3D9/D3D11/
  adaptera).

### J. Tablica rozszerzeń urządzenia i puste wskaźniki bez `_WIN64`

- **Lokalizacja:** `src/dxvk/dxvk_adapter.cpp:354-400`:
  `std::array<DxvkExt*, 43> devExtensionList = {{ ... }}` z trzema wpisami
  (`khrDeferredHostOperations`, `khrAccelerationStructure`, `khrRayQueries`)
  pod `#ifdef _WIN64`; `src/dxvk/dxvk_extensions.cpp:32-59`
  (`DxvkNameSet::enableExtensions` iteruje `0..numExtensions` i bez sprawdzenia
  wywołuje `ext->mode()` / `ext->name()`); powiązany guard
  `#ifdef _WIN64` dla pNext cech AS/ray query w `dxvk_adapter.cpp:553-563`.
- **Historia:** obecne w base/current i tagach `1.0.0`–`1.6.1`.
- **Przyczyna:** przy braku `_WIN64` tablica ma 43 sloty, ale tylko 40
  jawnych inicjalizatorów; pozostałe 3 są `nullptr`. `enableExtensions()`
  dereferencjuje każdy element. Na oficjalnym Windows x64 `_WIN64` jest
  zdefiniowane, więc błąd jest tam utajony; ujawnia się w nietypowej
  konfiguracji/przenośnym buildzie (np. Linux, toolchain bez `_WIN64`).
- **Skutki i warunki:** natychmiastowy crash (null dereference) przy
  tworzeniu urządzenia w buildzie bez `_WIN64`; w porcie linuksowym zablokowało
  to natywne urządzenie do czasu `7377f2c`.
- **Oryginał / port / poprawka:** upstream ma błąd przenośności; lokalnie
  `7377f2c` zmienił tablicę na `std::vector<DxvkExt*>` i dodał warunek
  `#if defined(_WIN64) || defined(__x86_64__)` dla rozszerzeń/cech RT.
  Minimalny patch upstream
  `0011-dxvk-adapter-use-vector-for-extension-list.patch` zmienia tylko
  `std::array` na `std::vector` (usuwa puste wpisy, zachowuje dotychczasowe
  zachowanie Windows; nie wymusza polityki rozszerzeń na innych platformach).
- **Dowody / test:** `test_extension_array_null.cpp`: bez `WIN64`
  `null_entries=3` (rc=1), z `-DWIN64` `null_entries=0` (rc=0); kod
  `dxvk_extensions.cpp:38-42`.
- **Pewność:** wysoka dla wady; niskie praktyczne znaczenie na oficjalnym
  Windows x64.
- **Status upstream:** obecny w base/current/tagach.
- **Rekomendacje:** patch `0011`; w opisie issue jasno zaznaczyć, że oficjalny
  Windows nie jest dotknięty, a pełne wsparcie innych platform wymaga osobnej
  decyzji.

## 3. Znaleziska dodatkowe i zmiany defensywne

### K. `WorkerThreadPool::m_numTasks` — niezainicjalizowany atomik (upstream)

- **Lokalizacja:** `src/util/util_threadpool.h:502`
  (`alignas(CACHE_LINE_SIZE) std::atomic_uint32_t m_numTasks;`), konstruktor
  linie 296-317 (brak inicjalizacji), użycia linie 332,340,345,390,397,411,463.
- **Historia:** obecny już w `98314db1`; w base/current i tagach
  `1.0.0`–`1.6.1`. Commit `f99c7ddf3` (2026-11-18) dodał/zmieniał `alignas`
  i krytyczne sekcje, ale nie dodał inicjalizacji.
- **Skutki:** `numTasksApprox()`/`isFullApprox()` zwracają śmieci; workerzy w
  trybie `!LowLatency` czekają na `m_numTasks > 0`, dekrementacja może
  niedoszacować/przekręcić licznik, a `assert(m_numTasks == 0)` w destruktorze
  może się wyzwolić. To ta sama klasa błędu co A i B (C++17 `std::atomic`).
- **Status w porcie:** **nie naprawione lokalnie** (nadal `m_numTasks` bez
  inicjalizatora w `sources/dxvk-remix/src/util/util_threadpool.h:502`).
- **Test/dowody:** `test_threadpool_num_tasks.cpp` kompilowany z nagłówkiem
  in-tree (`-DNDEBUG` + stub `env::setThreadName`) drukuje:
  `fresh idle WorkerThreadPool<8,false,false>::numTasksApprox()=3452816845 (expected 0)`,
  zwraca 1 (rc=1) na niepoprawionym drzewie.
- **Patch:** `0009-util-threadpool-initialize-m_numTasks.patch`
  (`m_numTasks{ 0 }`); issue `issue-09`, PR `pr-01`.
- **Pewność:** wysoka; **status upstream:** obecny w base/current/tagach.

### L. `sizeof type` bez nawiasów — rozszerzenie MSVC (upstream, przenośność)

- **Lokalizacja (base = current):**
  - `public/include/remix/remix.h:731` (`sizeof remixapi_InstanceInfoGpuInstancingEXT`)
  - `src/d3d9/d3d9_rtx.cpp:174` (`sizeof CapturedVertex`)
  - `src/dxso/dxso_compiler.cpp:575,605` (`sizeof CapturedVertex`)
  - `src/dxvk/rtx_render/rtx_asset_replacer.cpp:222,226` (`sizeof uint64_t`)
  - `src/dxvk/rtx_render/rtx_remix_api.cpp:147,571` (`sizeof uint64_t`, `sizeof float4x4`)
  - `bridge/src/util/util_remixapi.cpp` (24 wystąpień `sizeof remixapi_*`)
- **Historia:** nagłówek publiczny z GPU instancing `remix.h` od `178d48f1`
  (2026-02-20), obecny w tagach `remix-1.5.0`–`1.6.1`; pozostałe pliki już w
  `a64c875` i starszych tagach (`1.0.0`+).
- **Przyczyna:** standard C++ wymaga nawiasów wokół operandu typu
  (`sizeof(T)`); `sizeof typ` jest rozszerzeniem MSVC, odrzucanym przez
  GCC/Clang. Formy `sizeof h` / `sizeof result.viewToProjection` są poprawne
  (wyrażenia), więc ich nie zmieniano.
- **Skutki:** nie da się skompilować tych jednostek ani publicznego nagłówka
  GCC/Clang; dotyczy głównie portów i kompilatorów innych niż MSVC.
- **Status w porcie:** wewnętrzne wystąpienia zostały naprawione w `8c452c9` i
  późniejszych commitach; `public/include/remix/remix.h:731` nadal pozostał
  w lokalnym drzewie (do uzupełnienia).
- **Patch:** `0010-cpp-use-parentheses-for-type-sizeof.patch`; issue `issue-10`,
  PR `pr-06`; **pewność:** wysoka; **status upstream:** obecny w base/current
  i odpowiednich tagach.

### M. `rtx_generation_array.h` (`T{}`) — zmiana defensywna, nie potwierdzony błąd

- Lokalnie `7377f2c` zmieniło `rtx_generation_array.h` na value-initializację
  elementów `T{}` dla GCC/Clang. Przy obecnych typach nie potwierdzono
  reprodukcji błędu/UB w upstreamie; traktować jako defensywną zgodność
  kompilatora, **nie** zgłaszać jako potwierdzonego bugu bez dalszej analizy.
  Pewność: niska.

### N. `shutdownNativeRuntime` / `g_shutdownDevices` — błąd naszego portu

- Opisany w §2 F.4. Wymaga naprawy w porcie (usuwanie wskaźnika przy
  zniszczeniu urządzenia lub flaga na obiekcie). Nie dotyczy upstream; nie ma
  patcha upstream.

## 4. Testy, weryfikacja i ograniczenia narzędzi

### 4.1. Testy reprodukcyjne i regresyjne (uruchomione)

Uruchomiono `docs/upstream-contributions/tests/run_tests.sh` na bieżącym
checkoutcie (2026-12-14). Wynik końcowy: **10 passed, 0 failed**:

| Test | Wynik na niepoprawionym upstreamie / in-tree | Znaczenie |
|---|---|---|
| `test_uninitialized_atomics.cpp` GCC 14.2 C++17 | `atomic_bool=1`, `atomic_uint32=3452816845`, `pipeline fast path returns null without compiling=yes`; rc=1 (oczekiwane) | reprodukcja A/B |
| to samo GCC C++20 | `0/0`; rc=0 | kontrola: C++20 zeruje atomiki |
| to samo Clang 19 C++17/C++20 | jak wyżej: C++17 rc=1, C++20 rc=0 | potwierdzenie międzykompilatorowe |
| `test_extension_array_null.cpp` bez `WIN64` | `entries=43 null_entries=3`; rc=1 | reprodukcja J |
| to samo `-DWIN64` | `entries=43 null_entries=0`; rc=0 | kontrola: Windows x64 nie dotknięty |
| `test_singleton_destruction_order.cpp` bez `FIX_ORDER` | `USE-AFTER-DESTRUCTION...`, `SIGABRT`, rc=134 | reprodukcja G |
| to samo `-DFIX_ORDER` | poprawne zniszczenie, rc=0 | kontrola poprawki G |
| `scan_shader_capability.py .data/native/dxvk-shaders` | 3 moduły SPV z `CapabilityDrawParameters`: `dust_particles_vertex.spv`, `sky_dome_raster_vertex.spv`, `sky_mesh_projected_vertex.spv`; rc=0 | dowód dla I.1 |
| `test_threadpool_num_tasks.cpp` (in-tree header) | `numTasksApprox()=3452816845 (expected 0)`; rc=1 w stanie audytu | reprodukcja K; po wdrożeniu `30c646d` test z `EXPECT_FIXED=1` zwraca rc=0 (`numTasksApprox()=0`) |

Testy A/B/G/J/K są modelami/reprodukcjami opartymi na dokładnej semantyce
języka i kodzie; nie zastępują pełnego buildu Windows. `EXPECT_FIXED=1`
odwraca oczekiwanie tylko dla testu korzystającego z nagłówka in-tree
(`WorkerThreadPool::m_numTasks`, po nałożeniu patcha `0009`); modele
samodzielne zawsze odtwarzają swój model/control (patrz README).

### 4.2. Weryfikacja patchy upstream

Wszystkie 11 patchy z `docs/upstream-contributions/patches/` sprawdzono:

- indywidualnie `git apply --check` na `a64c875` i `99ef323` – **11/11 OK**
  dla obu wersji;
- sekwencyjnie `git apply` w kolejności `0001`…`0011` na `a64c875` i
  `99ef323` – **11/11 OK** dla obu wersji (brak konfliktów po umieszczeniu
  `onDestroy()` w `0005` poza hunkami `0003`).

Worktree weryfikacyjne znajdują się w ignorowanym `.data/audit-upstream/`
(`verify-base`, `verify-main`); nie zmieniono lokalnej gałęzi portu ani
submodułu.

### 4.3. Stan runtime po audycie (smoke test)

Runtime nie był modyfikowany w trakcie audytu. Wykonano szybki render
offscreen 320×180, 4 klatki z włączonymi wymaganymi zmiennymi środowiskowymi:

- `remix_offscreen_render 320 180 4 /tmp/audit-runtime.png`
- wynik: rc=0, zapisano PNG 320×180, nieczarnych pikseli 57600/57600,
  maks. składowa 255, średnia 183.70, brak komunikatu
  `[N] common device objects were not disposed of` w logu.
- Wcześniejsze testy etapu III (`docs/etap-iii.md`): POSIX 155/0, schemas
  23/23, l10n 18/18, `build_runtime_so.sh` `dlopen(RTLD_NOW)` OK, walidacja
  Vulkan bez błędów/VUID.

### 4.4. Ograniczenia narzędzi i pewności

- **MSVC niedostępny** w środowisku audytu: nie wykonano kompilacji ani testów
  Windows/MSVC; dla A/B/K wnioski oparte są na regule C++17, testach
  GCC/Clang i kodzie źródłowym, nie na uruchomieniu MSVC. Nie testowano też
  bezpośrednio `sizeof` na MSVC (wiadomo, że go akceptuje).
- **Pełny build upstream** wymaga Windows/WinSDK i zewnętrznych zależności;
  nie odtworzono go na Linuksie. Build `enable_rtxio=false` oceniono
  statycznie i na podstawie działającego portu z wyłączonym RTXIO, bez
  pełnego buildu Meson upstream. D3D11 nie był budowany w porcie
  (`-Denable_d3d11=true` nie jest częścią natywnego buildu Linux).
- **Sanitizery:** AddressSanitizer został użyty wcześniej i opisał UAF w F
  (`docs/etap-iii.md` §14.2, commit `d844530`); w tej sesji nie powtarzano
  pełnego biegu ASan/UBSan/TSan na całym runtime. Brak pełnych wyników TSan
  i UBSan dla runtime; nie wyciągano z nich wniosków.
- **Analizatory statyczne:** `clang-tidy`/`scan-build` były niedostępne;
  próba `clang++ --analyze` na `dxvk_native_runtime.cpp` zatrzymała się na
  brakujących include'ach OpenUSD; próba GCC `-fsyntax-only -Wall` nie została
  ukończona z powodu konfiguracji komendy. Nie traktować tych prób jako
  dowodu braku błędów.
- **Walidacja Vulkan:** wyniki VUID pochodzą z wcześniejszego etapu
  (`docs/etap-iii.md` §15.4, 0 błędów/VUID po poprawkach cech); w audycie nie
  powtarzano pełnej sesji walidacji, bo runtime nie był zmieniany.
- **Historia/tagi:** tagi release są na osobnych gałęziach; obecność błędu w
  tagach ustalono przez bezpośrednie `git show tag:plik`, a nie przez
  `git tag --contains`. API GitHub issues/PR (82 pozycje) sprawdzono pod kątem
  duplikatów: PR #120 dotyczył tylko capability SER przy kompilacji shaderów,
  #116/#117 dotyczyły Slang, #138 dotyczyło locale-facet UAF w logowaniu przy
  shutdownie (inny przypadek) – nie znaleziono istniejącego zgłoszenia dla
  A–L.
- **Ograniczenie testów modelowych:** `test_uninitialized_atomics.cpp`,
  `test_extension_array_null.cpp`, `test_singleton_destruction_order.cpp` to
  minimalne modele życia/układu, a nie kompilacja pełnych klas upstream;
  `test_threadpool_num_tasks.cpp` używa rzeczywistego nagłówka in-tree.

## 5. Materiały upstream i rekomendowana kolejność

Katalog `docs/upstream-contributions/` zawiera:

- `patches/` – 11 minimalnych patchy (Windows-compatible), patrz tabela w §1
  i README;
- `issues/` – 11 angielskich szkiców zgłoszeń z opisem przyczyny, reprodukcją,
  zakresem wersji i odniesieniem do patcha/testu;
- `prs/` – 7 angielskich szkiców PR grupujących logicznie powiązane patche;
- `tests/` – testy reprodukcyjne/regresyjne oraz `run_tests.sh`;
- `README.md` – mapowanie, polecenia weryfikacji i status „not published”.

**Rekomendowana kolejność działań:** najpierw poprawki portu N (`g_shutdownDevices`)
i K (`m_numTasks`) oraz uzupełnienie `sizeof` w `public/include/remix/remix.h`
w naszym drzewie, potem – po decyzji użytkownika – publikacja szkiców upstream
(np. PR-y `pr-01`…`pr-07` jako osobne, małe zmiany). Żadnych materiałów nie
wysłano ani nie opublikowano; etap IV i `HdRemix.so` pozostają wstrzymane.


## 6. Aktualizacja po wdrożeniu popraw (2026-12-14)

Po audycie wdrożono w porcie wszystkie potwierdzone poprawki:

- **port:** `83f9192` (stan zamykania na `DxvkDevice` zamiast
  `g_shutdownDevices`), `30c646d` (`WorkerThreadPool::m_numTasks`),
  `86fc7bb` (`sizeof(type)` w publicznym nagłówku i Bridge), `8d46214`
  (bezwarunkowa kolejność `FileWatch`/`AssetDataManager`);
- **upstream:** `b2b8260` (D3D9 `shaderDrawParameters`), `3d657ea` (D3D11
  pole cechy), `9dd6721` (SER przez `DxvkDeviceFeatures`, zastępujące
  tymczasowe `8ea189e`); patche `0001`, `0002`, `0003`, `0005`, `0011`
  były już wcześniej wdrożone w porcie (`c2162ad`, `d844530`,
  `8c452c9`/`568bbd1`, `568bbd1`, `7377f2c`);
- **testy:** dodano `tools/native/tests/runtime_lifecycle_tests.cpp` +
  `run_runtime_lifecycle_tests.sh` (100 cykli + warmup, aktywne watki,
  równoległe/wielokrotne zamykanie, FD/RSS/adresy, walidacja) oraz
  `tools/native/run_offscreen_regression.sh` + `compare_render_images.py`
  (3 obrazy referencyjne, 20 niezależnych przebiegów, walidacja);
- **wyniki:** 232 moduły skompilowane (0 błędów), cykl życia 100+1 urządzeń
  (101 teardownów, 13 ponownych użyć adresu, FD delta 0, RSS plateau),
  20/20 identycznych renderów (`805a1bb8…`), wszystkie 3 obrazy pixel-identical
  z referencją stage III, 0 błędów walidacji Vulkan; szczegóły i status
  Windows/Linux oraz sanitizerów:
  `docs/native-runtime-milestone-1.md` oraz
  `docs/upstream-contributions/VERIFICATION.md`.

Dla materiałów upstream nie publikowano nic; poprawki D3D9/D3D11 pozostają
oznaczone jako zweryfikowane tylko statycznie (brak Windows/D3D11 w środowisku),
a wszystkie szkice oczekują na niezależną recenzję.

**Dodatkowe znalezisko z UBSan (2026-12-15):** uruchomienie testów cyklu życia
z `-fsanitize=address,undefined` ujawniło niezdefiniowane zachowanie w
`RtxOption<T>` (`src/dxvk/rtx_render/rtx_option.h:629,652,672`): konstruktory
wywołują nie-statyczną metodę `getOptionType()` na obiekcie, którego klasa
pochodna nie została jeszcze skonstruowana (mem-initializer klasy bazowej;
UBSan `invalid vptr`). Poprawka lokalna `8b97f43` zmienia `getOptionType()` na
`static`; przygotowano też `patches/0012-rtx-option-static-getOptionType.patch`,
`issues/issue-12-...` i `prs/pr-08-...` (status: szkic oczekujący na recenzję;
dowód wykonawczy po przebudowie sanitizerów znajduje się w
`docs/native-runtime-milestone-1.md`).

Kolejne uruchomienie UBSan ujawniło `SHA1Update(nullptr, 0)` wołające `memcpy`
z pustym wskaźnikiem (nonnull UBSan) przy statycznej inicjalizacji
`g_nullHash` w `dxvk_state_cache.cpp:28`. Poprawka lokalna `0ad8cdc` dodaje
wczesny powrót dla `len == 0`; przygotowano
`patches/0013-util-sha1-skip-empty-update.patch`, `issues/issue-13-...` i
`prs/pr-09-...` (szkic, oczekuje na recenzję). UBSan wykrył też ODR/preempcję
`Logger::s_instance` między runtime a `usdg.so` — naprawiono budując pluginy
USD z `-Wl,-Bsymbolic` (commit w projekcie głównym).


## 7. Aktualizacja etapu 5 (2026-12-17): pełna lista znalezisk i stan względem bieżącego upstream

### 7.1. Zakres i metoda

- Bieżący upstream: `origin/main = 0c86b585` (17.12.2026, 32 commity ponad baseline
  portu `a64c875`). Każdy patch z `docs/upstream-contributions/patches/` sprawdzono
  `git apply --check` (oraz `--check -R` i `--3way`) w czystym worktree
  `.data/tmp/upstream-patchcheck-20261217`.
- Lista obejmuje wszystkie znaleziska od początku projektu: A–N z §1–§3,
  znaleziska UBSan (§6), szkice 14–18 z etapu VI oraz nowe znaleziska etapu 5.
  W repozytorium nie ma pliku ani commitu oznaczonego jako pochodzący od DeepSeek.
  Znaleziska z wcześniejszych sesji (w tym prowadzonych innym modelem) są więc ujęte
  przez ich ślad w kodzie, dokumentach i szkicach 14–18, a nie przez autorstwo.
- Pewność: *wysoka* oznacza reprodukcję i kod; *średnia* oznacza kod bez pełnej
  reprodukcji; *niska* oznacza hipotezę.

### 7.2. Błędy w kodzie NVIDIA RTX Remix (dxvk-remix, toolkit-remix, NRD)

| ID | Komponent / plik | Przyczyna | Commit wprowadzający | Status w `0c86b585` | Wpływ Linux / Windows | Reproduktor / test regresyjny | Poprawka minimalna | Pewność |
|---|---|---|---|---|---|---|---|---|
| A | `dxvk_raytracing.h` `m_isCompiled` | atomik bez inicjalizacji (C++17) | `98314db1` | obecny (patch 0001 nakłada się) | oba: niedeterministyczne pomijanie kompilacji | `tests/test_uninitialized_atomics.cpp` | `0001` | wysoka (GCC/Clang), średnia (MSVC) |
| B | `dxvk_state_cache.h` `m_workerCompilingRemixShaders` | j.w. | `98314db1` | obecny (0002) | oba | j.w. | `0002` | wysoka |
| E | `rtx_initializer.cpp`, `rtx_texture_manager.cpp` | brak guardów `WITH_RTXIO`; `startAsync` nie startuje | `98314db1` / `e1b727c9` | obecny; **0003 wymaga odświeżenia** (konflikt kontekstu po `d4181f42`: destruktor zamieniono na `onDestroy()`) | build bez RTXIO (oba) | build `enable_rtxio=false` | `0003` (do odświeżenia) | wysoka |
| G | `rtx_asset_data_manager.cpp` / `FileWatch` | kolejność niszczenia statycznych singletonów | `3aed5482` | obecny (0004 nakłada się); `b5376509` (16.12) zmienia cykl życia wątku `FileWatch` — niezależnie od tego `~AssetDataManager` nadal może użyć zniszczonego obiektu, do ponownej weryfikacji po rebase | oba przy wyjściu procesu | `tests/test_singleton_destruction_order.cpp` | `0004` | wysoka (baseline), średnia (po `b5376509`) |
| H | `rtx_texture_manager.*` | async runner trzyma `Rc<DxvkDevice>` (cykl) | `e1b727c9` | **naprawiony w upstream** przez `d4181f42` (15.12, `RtxTextureManager::onDestroy()` usuwa runnery); patch 0005 jest zbędny | oba | log `common device objects were not disposed`; lifecycle 100 cykli | — (wycofać 0005 przy publikacji) | wysoka |
| I.1 | `d3d9_device.cpp` | brak `shaderDrawParameters` | `98314db1` | obecny (0006) | Windows D3D9 (VUID) | `tests/scan_shader_capability.py` | `0006` | wysoka (statycznie) |
| I.2 | `d3d11_device.cpp` | nieistniejące pole cechy | — (zmiana struktury cech) | obecny (0007) | build D3D11 | kompilacja D3D11 | `0007` | wysoka (statycznie) |
| I.3 | `dxvk_adapter.cpp` | SER bez struktury cech Vulkan | `98314db1` | obecny (0008) | oba (naruszenie specyfikacji) | warstwy walidacji | `0008` | wysoka |
| J | `dxvk_extensions.h` | 3 puste wpisy bez `_WIN64` | `98314db1` | obecny (0011) | Linux / nie-x64 | `tests/test_extension_array_null.cpp` | `0011` | wysoka |
| K | `thread_pool.h` `m_numTasks` | atomik bez inicjalizacji | `98314db1` | obecny (0009) | oba | `tests/test_threadpool_num_tasks.cpp` | `0009` | wysoka |
| L | 7 plików, publiczny `remix.h` | `sizeof type` (rozszerzenie MSVC) | `98314db1`, `178d48f1` | obecny (0010) | GCC/Clang | kompilacja | `0010` | wysoka |
| O (12) | `rtx_option.h` | wywołanie nie-statycznej metody przed konstrukcją klasy pochodnej (UBSan `invalid vptr`) | prawdopodobnie `ab962a5f` (03.02.2026) | obecny (0012) | oba (UB, obecnie nieszkodliwe) | UBSan start/render | `0012` | wysoka |
| Q (14) | `rtx_nrd_context.cpp` `~NRDContext` | instancja NRD nie jest niszczona przed zwolnieniem biblioteki | `a3379f90` (09.10.2023) | obecny (destruktor bez zmian) | oba: wyciek instancji; Linux: kod NRD po `dlclose` | lifecycle + `run_hdremix_plugin_tests.sh` | `DestroyInstance` przed `FreeLibrary` (szkic issue-14, bez patcha) | wysoka |
| **R (19)** | `rtxdi_temporal_history.slangh` / `rtx_rtxdi_rayquery.cpp` | `ReprojectionConfidence` czytany pod pikselem reprojekcji i zapisywany pod bieżącym pikselem w tym samym dispatchu (wyścig RW między wątkami) | `98314db1` (05.04.2023), ostatnia zmiana `8b31054d` | **obecny** | oba: zależne od kolejności wątków GPU oświetlenie bezpośrednie (bez RR); z RR maskowane | `tools/diag/rtxdi_fix_determinism.sh` (20 renderów/konfigurację), bufor `m_reprojectionConfidence` deterministyczny po poprawce | **`0014`** (kopia z poprzedniej klatki przed dispatchem) | wysoka |
| S | `rtx_neural_radiance_cache.cpp` `calculateNumTrainingIterations` | poniżej 8192 uśrednionych rekordów zwraca 0 iteracji; przy małej rozdzielczości cache przestaje się uczyć po kilku klatkach | `e1b727c9` (03.2025) | obecny, celowa heurystyka (oszczędność kosztu) | oba, ale tylko przy niskiej rozdzielczości (offscreen 427×240 ≈ 2900 rekordów); przy 1080p rekordów jest ok. 20× więcej | trace `RTX_NRC_LINUX_TRACE` | w naszej niezależnej bibliotece NRC min. 1 iteracja (`1a75aa33`); dla upstream tylko opis | średnia (wpływ na Windows nieweryfikowany) |
| T (15) | toolkit-remix `omni.flux.nvtt.core` | Windows-only NVTT/FreeImage/`nvcuda.dll` | snapshot `3fa9ea2` | nie sprawdzano nowszego toolkit | tylko Linux | testy Toolkit | backend `rtx_texconv` (port) | wysoka |
| U (16) | NRD v4.14.0 + MathLib v11 | usunięte `col2`/`GetRow0()` | NRD `v4.14.0` | n/d (zewnętrzne repo NVIDIA) | build (oba przy nowej MathLib) | `build_nrd.sh` | `tools/patches/nrd-4.14.0-mathlib-compat.patch` | wysoka |

Obserwacja o niskiej wadze, niezweryfikowana na Windows (AA): `rtx_context.cpp` w klatce zrzutu
ekranu pomija konwersję sRGB całego wyjścia (`performSRGBConversion = !captureScreenImage`, obejście
TREX-553 z `98314db1`, przeniesione w `1d890433`). Ten sam obraz trafia przez blit do celu gry. Przy
back bufferze UNORM gra powinna więc dostać w tej jednej klatce obraz liniowy, ciemniejszy. Na
Linuksie widać to w rendererze testowym (`docs/etap-5-diagnostyka.md` §1). Wpływ na grę na
Windows nie był sprawdzany, dlatego nie powstał szkic zgłoszenia.

Błąd z kodu DXVK (nie NVIDIA): `SHA1Update(nullptr, 0)` (patch `0013`) pochodzi z
`ce603fa0` (DXVK, 2018) i nadal występuje w `0c86b585`.

### 7.3. Biblioteki i sterownik NVIDIA (kod zamknięty)

| ID | Komponent | Obserwacja | Stan analizy | Pewność przypisania |
|---|---|---|---|---|
| V (17) | WSI Wayland w `libnvidia-glcore` 620.70.10 | FIFO `vkQueuePresentKHR` blokuje się przy pierwszej klatce | obejście MAILBOX w porcie | wysoka |
| W (18) | NGX `libnvidia-ngx`/NVML | 6 `eventfd` na cykl Init/Shutdown1 | obejście: leniwe NGX | wysoka |
| X | `libnvidia-eglcore` +0xd5441d (offscreen) i `libnvidia-glcore` +0xe7234b (Kit) | sporadyczne SIGSEGV przy starcie; w jednym rdzeniu (01:17) żaden wątek aplikacji nie był w wywołaniu Vulkan, a wątek NVML był wewnątrz `NVSDK_NGX_VULKAN_Init_Ext2`; dwa rdzenie bez aktywnego NGX | **nie przypisano** do sterownika; najpierw wykluczenie złego użycia API, potem pętle startowe (§6 etapu 5) | niska |

### 7.4. Biblioteki zewnętrzne (nie NVIDIA)

| ID | Komponent | Obserwacja | Stan | Pewność |
|---|---|---|---|---|
| Y | glibc `ld.so` przy zamykaniu procesu `runtime_lifecycle_tests` | skok do nierelokowanej wartości `.fini_array` z `libNRD.so` (0x3760), rdzeń `.data/diag/cores/core.lifecycle.126955` (plik zrzutu usunięty 18.12; zostały `stack/maps/modules.126955.txt`) | reproduktor `nrd_dlopen_cycles.cpp` (zbalansowane, wątki, `exit` w wątku, wyciek, podwójne `dlclose`) **nie odtwarza**; przyczyna otwarta (kandydat: wyścig `dlclose` z `exit` w naszym kodzie zamykania) | niska |
| Z | Monado 25.1.0 (in-process) | wątek kompozytora wywołuje `dispatch_compute`, gdy `xrt_syscomp_destroy` zatrzymuje ten wątek podczas `xrDestroyInstance` (stos z rdzenia 3852160) | sekwencja wywołań po naszej stronie (utworzenie instancji, `xrGetSystem`, rozszerzenia Vulkan, `xrDestroyInstance`) jest poprawna; reproduktor poza RTX Remix (`openxr_instance_cycles.cpp`, 240 cykli, kompozytor główny i zerowy) **nie odtwarza** awarii, więc potrzebny jest kontekst naszego procesu; test OpenXR używa obejścia `XRT_COMPOSITOR_NULL=1` | średnia (zewnętrzne), bez reproduktora |
| SL | publiczny Slang 2026.24.1 (natywny kompilator) | inny SPIR-V niż fork NVIDIA 2025.10; obraz zmieniają wyłącznie integratory pośrednie (miss i closest-hit), 57–59 dB, bez przesunięcia jasności | nie znaleziono błędu: `NMin`/`NMax` nie są przyczyną (test podmiany), układ buforów stałych identyczny; różnica numeryczna generowanego kodu; Wine pozostaje domyślne | wysoka co do lokalizacji, brak defektu |

### 7.5. Błędy portu, hosta i konfiguracji budowania (nasze)

| ID | Opis | Commit wprowadzający → poprawka | Pewność |
|---|---|---|---|
| C, D, F, I.4, N | opisane w §1–§3 | §6 | wysoka |
| ODR `Logger::s_instance` | preempcja symbolu między runtime a `usdg.so` | build pluginów USD z `-Wl,-Bsymbolic` | wysoka |
| **Dryf obrazu offscreen** | zmiana flag z AVX-512 na `-march=x86-64-v2` zmieniła łączenie FMA w GCC (`-ffp-contract=fast`); obraz różnił się od referencji etapu 3 o ≤7/255 | `4ec9c13` (16.12) → `4494a02` (`-ffp-contract=off`); restart i środowisko wykluczone (`docs/offscreen-reference-drift-20261216.md`) | wysoka |
| Częściowa przebudowa po zmianie nagłówka | złamane ABI `RtxResources`, SIGSEGV w konstruktorze `RtxPass` | proces: po zmianie nagłówka tylko pełny build | wysoka |
| `build_shaders.sh` | `slangc.exe` rozpakowany bez bitu wykonywalności, test `-x` zawodził | `109c156` | wysoka |
| NRC (nasza niezależna biblioteka) | po 7 klatkach brak treningu przy małej liczbie rekordów (zob. S) | `1a75aa33` | wysoka |
| Renderer testowy: podwójne kodowanie sRGB | cel `B8G8R8A8_SRGB` + konwersja sRGB w runtime: klatki pośrednie rozjaśnione, poprawna tylko ostatnia klatka (zrzut); referencje nie były dotknięte | opcja `OFFSCREEN_UNORM_TARGET` (`7edb934`), metryka migotania liczona tylko z klatek pośrednich (`632fbd9`) | wysoka |
| Skrypty kolejek diagnostycznych | ścieżki ze spacjami bez cudzysłowów i pliki bez bitu wykonywania: część zadań się nie wykonała | poprawione, zadania powtórzone (`23d8081`) | wysoka |

### 7.6. Niedeterminizm bez ustalonej przyczyny (nie zakwalifikowany jako błąd)

- ~~NRD, osobne instancje direct/indirect, tylko ścieżka specular~~ — **przyczyna ustalona
  18.12**, zob. 7.8: wyścig danych przez odszumianie w miejscu (wejście = wyjście NRD).
- **RTXDI, początkowe próbkowanie/cieniowanie** w konfiguracji minimalnej (1 odbicie,
  bez denoisera): krótkie poziome odcinki (5–8 px). Znika przy `rtx.useRTXDI=False`.
  Pozostaje bez reuse czasowego, przestrzennego, best lights, NEE cache i ASLR.
- **NRC**: atomiki zmiennoprzecinkowe w treningu, niedeterminizm z założenia.

Dla tych przypadków kryterium regresji ma charakter statystyczny (rozrzut 20
przebiegów), a nie bitowy. Liczby są w raporcie etapu 5.

### 7.8. Nowe znalezisko (18.12): NRD odszumia w miejscu, wyścig w pre-pass RELAX

| Pole | Wartość |
|---|---|
| Miejsce | `rtx_nrd_context.cpp` `NRDContext::dispatch`, wywołanie z `RtxContext::dispatchDenoise` |
| Błąd | `IN_*_RADIANCE_HITDIST` i `OUT_*_RADIANCE_HITDIST` to ten sam obraz; dispatch z pre-pass blur czyta sąsiednie teksele, które ten sam dispatch nadpisuje |
| Dowód | `RTX_DIAG_NRD_ALIAS_LOG`: „RELAX_DiffuseSpecular - Pre-pass” czyta typy 7/8 i zapisuje 19/20 tego samego obrazu; 20/20 różnych obrazów → 3/20 z kopią |
| Platformy | oba (kod niezależny od systemu; Windows nie sprawdzony) |
| Skutek | niedeterministyczny i lekko zaszumiony specular direct; PSNR vs PT +0,16…+0,51 dB po poprawce |
| Poprawka | kopia aliasowanych wejść przed dispatchami (`RTX_NRD_COPY_INPUT=1`, `b799b01a` + `3167a2d8`), koszt w granicach szumu |
| Pewność | wysoka |

### 7.7. Stan patchy względem `0c86b585`

| Patch | Wynik |
|---|---|
| 0001, 0002, 0004, 0006–0014 | nakładają się bez zmian |
| 0003 | konflikt kontekstu w `rtx_texture_manager.cpp` (destruktor → `onDestroy()` w `d4181f42`); część `rtx_initializer.cpp` nakłada się; wymaga odświeżenia przed publikacją |
| 0005 | zbędny: upstream naprawił cykl w `d4181f42` (przyczyna konfliktu w `dxvk_device.cpp`/`rtx_texture_manager.h`) |

Nic nie opublikowano. Wszystkie szkice czekają na decyzję użytkownika.

## 8. Aktualizacja etapu 6 (2026-12-18)

### 8.1. Kod NVIDIA RTX Remix

| Znalezisko | Miejsce | Skutek | Poprawka | Pewność |
|---|---|---|---|---|
| Presety graficzne podmieniają wybrany przez użytkownika integrator Importance Sampled na SHaRC | `rtx_options.cpp`, `applyIndirectPreset` | przy każdym presecie innym niż Custom tryb `rtx.integrateIndirectMode = 0` (tryb referencyjny) daje SHaRC bez komunikatu; w naszych badaniach kolumny „IS” były SHaRC | `2f996f55` (IS zostaje jak ReSTIR GI), szkic `issue-21` + łatka `0016`, nakłada się na `0c86b585` | wysoka, że zachodzi; średnia, że jest niezamierzone |
| NRD w miejscu (7.8) | `rtx_nrd_context.cpp` | jak w 7.8 | kopia domyślnie od `f8658749` (`RTX_NRD_COPY_INPUT=0` wyłącza), łatka `0015` odświeżona | wysoka |

### 8.2. Sterownik NVIDIA (kod zamknięty)

| Znalezisko | Dowód | Pewność przypisania |
|---|---|---|
| Pamięć przydzielana przy kompilacji pipeline'ów RT nie wraca po `vkDestroyDevice`; +6,4 MB na cykl urządzenia | reproduktor wyłącznie Vulkan, bez DXVK i Remix (`tools/native/tests/rt_pipeline_leak_repro.cpp`), 1000 cykli: RSS 332 MB → 6,57 GB, żywe alokacje pod `vkCreateRayTracingPipelinesKHR` (`libcuda`, `libnvidia-rtcore`, `libnvidia-eglcore`); bez ponownego tworzenia urządzenia brak wzrostu żywych alokacji; walidacja bez komunikatów | wysoka (minimalny reproduktor, brak kodu aplikacji poza wywołaniami Vulkan) |
| Livelock w `libnvidia-gpucomp` (cykliczna lista) przy kompilacji z kontekstami OpenGL | 2 zawieszenia w 1500 przebiegach `driver_init_stress`, tylko w konfiguracjach z GL; wszystkie wątki kompilatora pod tymi samymi adresami co w livelocku z 16.12 | średnia (sygnatura powtarzalna, częstość niska) |

### 8.3. Niedeterminizm RTXDI (7.6) — nie odtworzono

164 przebiegi z 18.12 (binarka etapu 5 i etapu 6, reuse wyłączony i włączony, 2, 4 i 40 klatek,
5 wariantów próbkowania) dały identyczne bufory rezerwuarów, oświetlenie bezpośrednie i obraz
końcowy. Ta sama binarka i konfiguracja 17.12 dawała 7 różnych obrazów na 12. Przyczyny w kodzie
nie wskazano. Pozycja pozostaje w 7.6 jako nieodtwarzalna. Łatki nie zaproponowano.

## 9. Aktualizacja etapu 7 (2026-12-19)

Szczegóły: `docs/etap-7.md`.

### 9.1. Kod NVIDIA RTX Remix

| Znalezisko | Miejsce | Skutek | Poprawka | Pewność |
|---|---|---|---|---|
| Podczas asynchronicznej kompilacji shaderów runtime pomija path tracing i zostawia poprzedni obraz | `rtx_context.cpp` (`asyncShaderCompilationActive`) | po edycji sceny viewport pokazuje starą klatkę, dopóki trwa kompilacja; zachowanie zamierzone, ale niewidoczne dla użytkownika i testów (porażka aftermath_kit z etapu 6, test `depth` w etapie 7) | brak zmiany runtime'u; eksport `hdremix_shadercompilationcount()`, testy czekają na koniec kompilacji | wysoka (log klatek: wersja sceny rośnie, `compiling 1`, render 0,3–0,8 ms) |
| Wynik konfiguracji nrd_orbit zależy od stanu GPU (temperatura, taktowanie) | ścieżka NRD/RTXDI | PSNR względem średniej 70–72 dB przy starcie ≥ 48 °C, ok. 79 dB przy ≤ 47 °C (Spearman −0,44) | granice regresji z rozkładu i warunek temperatury (`reference-stage7-nrdorbit-v1`) | wysoka co do zjawiska; mechanizm nieustalony |
| Pass nieba nie inicjalizuje stanu stencila: bez końca nowe warianty potoku i wzrost cache stanów DXVK | `rtx_sky_compositor.cpp` (od `25d06ac6`, także `0c86b585`) | cache Toolkitu 35 409 z 35 483 wpisów to ta para shaderów; prewarm przy każdym urządzeniu; wstrzymany path tracing podczas kompilacji (nieaktualny obraz); czas sesji testów Toolkitu 311 s → 153 s po poprawce | `1a08f70b` (`= {}`), szkic `issue-22` + łatka `0017` | wysoka (analiza plików cache, weryfikacja przed/po) |


### 9.2. Sterownik NVIDIA (kod zamknięty)

| Znalezisko | Dowód | Pewność przypisania |
|---|---|---|
| A1: SIGSEGV w wątku sterownika przy starcie urządzenia (`libnvidia-glcore + 0xe7224d/+0xe7234b`) występuje także przy jednym wątku kompilacji i w rendererze okienkowym | Toolkit: bez ograniczenia 6/27, `startup` 1/73, `always` 1/35; renderer okienkowy 2 awarie w 2 przebiegach `fg_quality` (19.12), wcześniej 0; stosy w pakiecie v6 | wysoka co do miejsca (wątek sterownika, ten sam stos); mechanizm nieznany |

### 9.3. Błędy portu (nasze)

| Znalezisko | Skutek | Poprawka |
|---|---|---|
| Cache przekonwertowanych tekstur HdRemix w `/tmp` bez limitu | 1,3 GB w tmpfs (RAM); zapełniony `/tmp` przerwał budowę (ENOSPC) | `3408915a`: katalog cache użytkownika, limit 2048 MB |
| Testy HdRemix robiły zrzuty po stałej liczbie klatek | fałszywe porażki przy dłuższej kompilacji | czekanie na koniec kompilacji i 40 klatek zbieżności (`51fb1cd`, `6078464`, `a52272d`) |
| Test NRC w viewporcie: rozdzielczość, odczyt rozmiaru zrzutu, porównanie całych obrazów z ditheringiem | fałszywe porażki | `383d7af` |


## 10. Aktualizacja etapu 8 (2026-12-22)

Szczegóły: `docs/etap-8.md`. Uwaga: historia wszystkich gałęzi została w etapie 8 przepisana
(usunięcie nazwy użytkownika); skróty commitów w sekcjach 1–9 odnoszą się do historii sprzed
przepisania, mapowanie w `.data/tmp/filter-branch.log`.

### 10.1. Kod NVIDIA RTX Remix

Brak nowych błędów w otwartym kodzie. Poprawka sky compositora (sekcja 9.1) jest w gałęzi
`stage-8`; po niej i po resecie cache plik `kit.dxvk-cache` był stały przez 2,5 h (46 wpisów).

### 10.2. Sterownik NVIDIA (kod zamknięty)

| Znalezisko | Dowód | Pewność przypisania |
|---|---|---|
| A7: pamięć hosta rośnie o ok. 19 B na każde `vkQueueSubmit` i wraca dopiero przy `vkDestroyDevice`; Kit (ok. 2 000 submitów/s bez okna) rośnie ok. 280 MB/h | minimalny program Vulkan bez Kita i Remixa (`tools/diag/vk_gl_interop_repro.c`): liniowo przez 2,4 mln submitów, zależnie tylko od ich liczby; właściciel `libnvidia-eglcore` (jemalloc); w Kicie właściciel `libnvidia-glcore`, liczba żywych obiektów Vulkan stała | wysoka (reprodukcja bez kodu aplikacji) |
| A1: dwie awarie w pełnej regresji etapu 8 (Toolkit `remix_features`, `fg_quality` wayland fg2), sygnatury `glcore + 0xe7224d / + 0xe7234b`; powtórzenie obu kroków zaliczone | `coredump-info.858676.txt`, `coredump-info.876463.txt`, pakiet NVIDIA v8 | jak w sekcji 9.2 |

### 10.3. Błędy portu (nasze)

| Znalezisko | Skutek | Poprawka |
|---|---|---|
| Porównanie zrzutów w cyklu remasterowania nie czytało DDS float16 | fałszywy FAIL | `tools/diag/dds_to_png.py` |
| Zestawienie pełnej regresji nie wypisywało nowych kroków | wyniki tylko w logu | `465460f` |
