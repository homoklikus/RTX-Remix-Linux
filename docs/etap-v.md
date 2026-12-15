# RTX Remix Linux — etap V: transfer GPU, benchmarki, stabilność, kompletność scen i pełny remaster

Raport z piątego etapu. Uzupełnia `docs/etap-iv.md`, `docs/etap-iii.md` i
`docs/native-runtime-milestone-1.md`. Zawiera wyłącznie wyniki uzyskane na tej
maszynie (RTX 5090, Kit 110.1.1, OpenUSD 25.11, Vulkan + NVIDIA 620.70.10).

## 1. Stan wyjściowy i zakres

* Gałąź robocza: `stage-v-gpu-remaster` w repozytorium głównym,
  `sources/dxvk-remix` i `sources/toolkit-remix`.
* Etap IV zabezpieczony tagiem `native-toolkit-milestone-1`:
  root `17ebd8d`, `sources/dxvk-remix` `7f0e49d`,
  `sources/toolkit-remix` `3fa9ea2`.
* Zachowano trzy backendy (`remix`, `storm`, `rtx`), lokalizację PL/EN,
  ComfyUI, USDG oraz REST/MCP. Kod Windows (`HdRemix.dll`, backend `remix`
  na `win32`) nie został usunięty.

Zakres etapu:

1. Współdzielenie obrazu GPU między Vulkan a Hydra/HgiGL z zachowaniem
   awaryjnego readbacku CPU.
2. Samodzielne benchmarki i testy stabilności/lifecycle z oddzieleniem
   wydajności renderera od pętli UI.
3. Kompletność scen: materiały MDL/UsdPreviewSurface, alpha/opacity, mapy PBR,
   kategorie Remix, cząsteczki, instancjonowanie, światła, formaty tekstur,
   hot reload.
4. Diagnoza stabilności viewportu i cyklu życia delegata.
5. Pełny cykl remasteru: przechwycenie sceny, ComfyUI/PBRify, ingest DDS,
   materiał replacement, podgląd w Toolkit i playback w oryginalnym runtime.
6. Regresja i raport.

## 2. Transfer obrazu GPU

Domyślny transfer: `auto` (`RTX_HDREMIX_IMAGE_TRANSFER=cpu|gpu|auto`).
Tryb `gpu` wymaga:

* `VK_KHR_external_memory_fd` + `VK_KHR_external_semaphore_fd`,
* `GL_EXT_memory_object_fd` + `GL_EXT_semaphore_fd`,
* zgodności UUID urządzenia Vulkan i kontekstu GL,
* optymalnego tiling/linearnego formatu obrazu docelowego.

Obraz renderera jest renderowany do obrazu Vulkan, importowany do tekstury GL
(bez kopii przez CPU), a następnie **blitowany po stronie GPU**
(`glBlitFramebuffer`) do tekstury prezentacyjnej używanej przez Hydrę/HgiGL.
Nie jest to pełny zero-copy end-to-end (prezentacja przez HgiGL nadal wymaga
własnej tekstury docelowej), więc w raporcie i nazwach nie deklarujemy
„zero-copy”. Gdy wymagania interopu nie są spełnione, runtime loguje
`[HdRemix] GPU image sharing unavailable (...)` i wraca do readbacku CPU
(KMG/glReadPixels → `HdRenderBuffer`).

Pomiar dla 1080p (300 klatek, 40 rozgrzewki) pokazuje spadek czasu transferu
i synchronizacji z `transfer_ms=1.5770`, `sync_wait_ms=2.0332` (CPU) do
`transfer_ms=0.0193`, `sync_wait_ms=0.0053` (GPU).

## 3. Benchmarki i stabilność

Narzędzie: `tools/native/run_hdremix_benchmark.sh` +
`tools/native/tests/hdremix_benchmark_test.cpp`. Benchmark mierzy bezpośrednio
`Runtime::renderFrame`, niezależnie od limitu pętli UI Kitu, z 40 klatkami
rozgrzewki i 300 klatkami pomiarowymi (stan bez `--sample-gpu`).

### 3.1. Wyniki 720p–2160p

| Rozdzielczość | CPU fps | CPU ms | GPU fps | GPU ms | Przyspieszenie |
| --- | ---: | ---: | ---: | ---: | ---: |
| 720p (1280×720) | 371.35 | 2.693 | 686.36 | 1.457 | 1.85× |
| 1080p (1920×1080) | 228.28 | 4.380 | 504.95 | 1.980 | 2.21× |
| 1440p (2560×1440) | 153.26 | 6.525 | 371.28 | 2.693 | 2.42× |
| 2160p (3840×2160) | 75.73 | 13.204 | 207.24 | 4.825 | 2.74× |

Dodatkowe obserwacje z pełnych logów:

* `render_ms` (sam remix pass) jest zbliżony w obu trybach (~0.25–0.48 ms),
  różnica pochodzi z transferu i synchronizacji.
* RSS procesu przy 2160p: 2 157 628 kB (CPU) vs 2 043 080 kB (GPU) —
  ~114 MB mniej.
* Logi: `.data/native/tests/stage5_features/bench_clean/{cpu,gpu}_*.log`,
  podsumowanie `matrix_summary.txt`.
* Po sprzątnięciu kodu debug przebudowano benchmark i wykonano test
  kontrolny 1080p (40+100 klatek): CPU 203.53 fps / 4.913 ms,
  GPU 472.30 fps / 2.117 ms (transfer 0.0193 ms, sync 0.0054 ms).

### 3.2. Długie przebiegi

| Tryb | Klatki | fps | fd | RSS |
| --- | ---: | ---: | ---: | ---: |
| GPU 1080p | 4000 | 490.64 | 65 | 2 137 160 kB |
| CPU 1080p | 1500 | 221.21 | 65 | 2 135 992 kB |

Brak wycieku deskryptorów, stabilne p50/p95, brak błędów Vulkan.
Logi: `bench_clean/long_gpu.log`, `long_cpu.log`.

### 3.3. Lifecycle delegatu/runtime

Test `--lifecycle`: 5 pełnych cykli inicjalizacji/renderu/zamknięcia
w jednym procesie:

| Tryb | Cykle | failures | fd start→end | RSS start→end |
| --- | ---: | ---: | --- | --- |
| GPU | 5 | 0 | 27→43 | 110 740→488 556 kB |
| CPU | 5 | 0 | 27→41 | 110 776→465 820 kB |

Po poprawce liczenia błędów tryb CPU ma `gpuTextureActive()==false`.
`BENCH_MALLOC_TRIM=1` usuwa retencję allocatora — ślad `--lifecycle-trace`
pokazuje plateau RSS zamiast liniowego wzrostu (GPU ~505–549 MB,
CPU ~463–499 MB). Jednocyklowe powtórzenia (3×) nie wywołują segfaulta.
Logi: `bench_clean/lifecycle_*.log`.

## 4. Kompletność scen HdRemix

Zaimplementowano i zweryfikowano realnym renderem w Toolkit (backend `remix`):

* **Materiały**:
  * `UsdPreviewSurface` + `UsdUVTexture` (albedo, normal, roughness, metallic,
    emissive, opacity),
  * **MDL** (`AperturePBR_Opacity*` i pokrewne): override
    `GetMaterialRenderContexts()` (`mdl` przed uniwersalnym) oraz
    `GetShaderSourceTypes()` sprawia, że Hydra/USD popularyzuje materiały MDL
    z capture i projektów Toolkit; parser mapuje `diffuse_texture`,
    `normalmap_texture`, `reflectionroughness_texture`, `metallic_texture`,
    `emissive_mask_texture`, `diffuse_color_constant`,
    `reflection_roughness_constant`, `metallic_constant`,
    `opacity_constant`, `enable_opacity`, `enable_emission`,
    `emissive_color_constant`, `emissive_intensity`, `blend_enabled`,
    `use_legacy_alpha_state`, `alpha_test_type`,
    `alpha_test_reference_value`, `filter_mode`, `wrap_mode_u/v`.
  * Ścieżki assetów z capture zapisane z backslashami Windows są
    normalizowane i rozwiązywane względem katalogów załadowanych warstw USD
    (fallback `resolveAssetPathFallback`).
* **Alpha/opacity**: alpha test (`opacityThreshold>0` → `GREATER`, referencja
  `threshold*255`), blend `kAlpha` dla `opacity<1` lub podłączonej alfy,
  osobna tekstura opacity wypalana do KMG razem z albedo (naprawiono wcześniejsze
  podwójne mnożenie alfy dla tej samej tekstury).
* **Mapy PBR**: normal/roughness/metallic/emissive (stałe i tekstury).
* **Tekstury**: PNG/JPEG/BMP/TGA przez `stb_image` do cache KMG, DDS/KMG
  przekazywane natywnie, hot reload po fingerprintcie (ścieżka + mtime + size,
  także w pakietach USDG) unieważnia materiał i siatkę.
* **Kategorie Remix**: `remix_category:*` (w tym `hidden`, `ignore` itd.).
* **Cząsteczki**: schema + legacy, krzywe resamplowane do 24 próbek,
  `ParticleData` w `MeshData`, automatyczny bit `PARTICLE`, widoczne rozmiary
  w skali sceny.
* **Instancjonowanie**: `HdInstancer::_SyncInstancerAndParents` przed odczytem
  transformacji w `HdRemixMesh::Sync` (wcześniej instancje renderowały się
  w origin); `PointInstancer` działa.
* **Światła**: `DomeLight`, `DistantLight`, `SphereLight`, `RectLight`,
  `DiskLight`, `CylinderLight`, `simpleLight`.
* **DDS — poprawka linuksowa**: w `rtx_asset_data_manager.cpp`
  `DdsTextureData::data()` na Linuksie używał `std::call_once`, a
  `releaseSource()` zwalniał mapowanie i ustawiał `m_mapOk=false`, więc kolejny
  odczyt (np. po streamingu mipów) zwracał `nullptr` (`Texture mip data is
  unavailable`). Zamieniono na mutex + warunkowe mapowanie przy każdym
  odczycie po zwolnieniu. Dzięki temu DDS (BC4/BC5/BC7) ładują się zarówno
  w HdRemix, jak i w oryginalnym runtime.

Test: `tools/tests/hdremix_scene_features_test.py` — **wszystkie sprawdzenia
przeszły** (log `.data/native/tests/stage5_regression/scene_features/run.log`).
Test integracyjny `tools/tests/hdremix_integration_test.py` i StageCraft
również przechodzą (`PROBE PASS`).

## 5. USDG

* `tools/tests/hdremix_usdg_test.py` (backend `remix`): pakiet
  `.data/generated/usdg/bricks.usdg` otwiera się jako scena USD, plugin
  formatu `usdg` aktywny, siatka i tekstury z pakietu widoczne przez HdRemix —
  `PROBE PASS`.
* `tools/tests/usdg_package_test.py` (Storm): format `usdg`, 9 primów,
  24 wierzchołki, 24 indeksy, zrzut 1,77 MB.
* `tools/tests/usdg_assets_test.py`: SHA-256 trzech tekstur z pakietu zgodne
  z plikami źródłowymi (`bf92ae08…`, `6fec3ec9…`, `345d80c8…`).

## 6. Stabilność viewportu (błąd upstream)

`tools/tests/headless_viewport_probe.py` tworzy i niszczy surowe okna
viewportu w jednym procesie headless. Na wszystkich trzech backendach
(`storm`, `rtx`, `remix`) oraz z/bez `--no-window` proces prędzej czy później
kończy się SIGSEGV/SIGABRT (6 cykli). Backtrace'y
(`.data/native/tests/stage5_viewport/bt_*.txt`) wskazują wyłącznie biblioteki
Kitu/systemowe: `libcarb.glinterop.plugin.so`, `libgpu.foundation.plugin.so`,
`libomni.kit.scene_view.opengl.so`, `libX11`/`libGLX` (dla Storm dodatkowo
`libomni.ui.so`); w wątku błędu nie ma ramek HdRemix. Przyczyna to race
teardownu X11/GLX w Kicie, niezależny od delegata. Szczegóły:
`docs/upstream-kit-viewport-window-teardown.md`. Nie blokuje to ukrycia/
ponownego pokazania viewportu StageCraft ani 5-cyklowego testu delegatu.

Uwaga do skryptów własnych: oficjalne testy (`hdremix_integration_test.py`,
`hdremix_stagecraft_test.py`, `hdremix_scene_features_test.py`) kończą się
`rc=0`. Ad-hoc skrypt renderujący pojedynczy zrzut projektu przez
`open_stage_async` + `capture_viewport_to_file` i `app.post_quit(0)` potrafił
zawiesić się w shutdownie po zapisie pliku (zrzut był już kompletny);
w testach regresyjnych używany jest wzorzec z funkcją `safe_main()` i osobnym
`capture()`, który zamyka się poprawnie.

## 7. Pełny cykl remasteru

Wykonano cały cykl na legalnie dostępnych danych (lokalnie w `.data`,
nic nie opublikowano; pliki NVIDIA pozostały wyłącznie w katalogu roboczym):

1. **Przechwycenie sceny** — oryginalny `RemixSample.exe` + `D3DX9_43.dll` z
   pakietu runtime uruchomiony przez `/opt/wine-staging/bin/wine`
   (Wine 12.0-rc2) z własnym prefixem `.data/tmp/remaster/wineprefix-staging`.
   Capture: `.data/tmp/remaster/game/rtx-remix/captures/capture_2026-12-15_10-00-49.usd`
   (`meshes/`, `materials/`, `lights/`, `textures/`).
2. **Projekt Toolkit** — utworzony przez `ProjectWizardCore.setup_project`
   (headless): `.data/tmp/remaster/game/rtx-remix/mods/MyRemaster/`
   (`MyRemaster.usda`, `mod.usda`, `deps -> ../../..`).
3. **ComfyUI/PBRify** — prawdziwe wywołanie `POST /prompt` do serwera
   `127.0.0.1:8190` z workflow
   `sources/ComfyUI-RTX-Remix/api_workflows/integration_pbrify.json` na
   legalnej teksturze **CC0 ambientCG Bricks075A**
   (`Bricks075A_1K-JPG_Color.jpg` → `bricks075a_color.png`).
   Prompt id `e2bc273a-e033-4be7-a593-d1c0800f83ba`, wynik w
   `.data/comfyui/ComfyUI/output/2026_12_15_10_26_35/`:
   `albedo_00001_.png`, `normal_ogl_00001_.png`, `roughness_00001_.png`,
   `height_00001_.png` (4096×2048). Kopie źródłowe i `provenance.json` leżą w
   `MyRemaster/assets/bricks/`.
4. **Ingest DDS** — konwersja przez NVIDIA Texture Tools
   (`nvtt_export.exe`, uruchomiony przez Wine): albedo → BC7 sRGB,
   normal → BC5 liniowy, roughness/height → BC4 liniowy, z pełnym łańcuchem
   mipmap. Oryginalny runtime akceptuje wyłącznie `.dds`; wcześniejsza próba
   z `.png` dała `Unsupported image file format, use the RTX-Remix toolkit…`.
5. **Materiał replacement** —
   `.data/tmp/remaster/game/rtx-remix/mods/MyRemaster/materials/PBR_Bricks.usda`
   (`AperturePBR_Opacity.mdl` z `inputs:diffuse_texture=../assets/bricks/albedo.dds`,
   `normalmap_texture`, `reflectionroughness_texture`) oraz override w
   `mod.usda`:
   `over "RootNode" / over "Looks" / over "mat_23E0B3D6421D8C22" (references = @./materials/PBR_Bricks.usda@</Looks/PBR_Bricks>)`.
6. **Podgląd w Toolkit (HdRemix, po nowym otwarciu procesu)** — render
   1920×1080:
   zrzut `.data/tmp/remaster/render_after_remaster_final/render.png`.
   W porównaniu z capture sprzed podmiany (`render_before/render.png`) zmienia
   się powierzchnia z materiałem (średnia różnica w obszarze obiektu 9,91;
   widoczna ciepła tekstura zamiast jednolitej szarości).
7. **Playback w oryginalnym runtime** — ten sam projekt odczytany przez
   oryginalny `RemixSample.exe` pod Wine-staging (`rtx.enableReplacementAssets`
   domyślnie aktywne; bez błędów `Unsupported image file format`). Zrzut:
   `.data/tmp/remaster/playback_mod.png` (DDS screenshot
   `rtxImagePostTonemapping_…dds` zdekodowany do PNG). Baseline bez moda:
   `.data/tmp/remaster/playback_base.png`. Porównanie: różnica średnia w
   regionie logo `R` **25,78** (pełny obraz 1,99), wizualnie widoczna tekstura
   cegieł na logo zamiast zielono-czerwonego materiału bazowego
   (`playback_before_after_R.png`). Logi:
   `.data/tmp/remaster/wine_playback.out`, `wine_playback_base.out`.

Uwaga: w tej capture oryginalny materiał `mat_23E…` jest przypięty do logo
`R`; pozostałe materiały ścian/podłogi pochodzą z samej gry i pozostają
niezmienione — remaster podmienia przechwycony materiał.

## 8. Regresja (wyniki końcowe)

Logi w `.data/native/tests/stage5_regression/` (oraz wskazane katalogi).

| Test | Wynik |
| --- | --- |
| `tools/native/run_posix_tests.sh` | 155/155, 0 błędów |
| `tools/native/run_runtime_lifecycle_tests.sh` | cycles 100+1, active-workers 5, concurrent-shutdown 2 — OK |
| `tools/native/run_offscreen_regression.sh` | 20/20 identycznych (SHA-256 `805a1bb8…`), 3/3 exact=1 vs referencja etapu III, walidacja Vulkan 0 błędów |
| `tools/native/run_hdremix_plugin_tests.sh` | 5 cykli, `queries OK`, `errors_clean=1` |
| `tools/tests/hdremix_integration_test.py` (remix) | `PROBE PASS` |
| `tools/tests/hdremix_stagecraft_test.py` (remix) | `PROBE PASS` |
| `tools/tests/hdremix_scene_features_test.py` (remix) | wszystkie sprawdzenia PASS |
| `tools/tests/hdremix_usdg_test.py` (remix) | `PROBE PASS` |
| `tools/tests/usdg_package_test.py` / `usdg_assets_test.py` | format `usdg`, 9 primów, zrzut; SHA-256 3/3 zgodne |
| `tools/tests/l10n_test.py` (PL) | `PROBE PASS` |
| `tools/l10n/audit.py --fail-on-missing` | 1576/1576 (100,0%), 0 błędów |
| `tests-lightspeed.hydra.remix.core.sh --no-window` | 45/45 |
| `tests-lightspeed.l10n.sh --no-window` | 18/18 |
| `tests-lightspeed.trex.schemas.sh --no-window` | 23/23 |
| `tests-lightspeed.trex.viewports.shared.widget.sh --no-window` | 63/63 |
| `tests-lightspeed.trex.viewports.manipulators.sh --no-window` | 56/56 |
| `tools/tests/comfyui_connect_test.py` | 6 workflow, `PROBE PASS` |
| `tools/tests/services_probe.py` | REST `/status` 200 `OK`, 40 ścieżek; MCP initialize + 35 narzędzi |
| `tools/tests/rtx_scene_test.py` (storm / remix / rtx) | zrzuty 139 635 B / 224 891 B / 1 773 914 B |
| `tools/tests/pbrify_scene_test.py` (rtx, PBRify Bricks) | zrzut 3 604 946 B |
| `tools/native/run_hdremix_benchmark.sh build` + sanity 1080p | CPU 203.53 fps, GPU 472.30 fps |

Uwaga: podczas pierwszego przebiegu offscreen regression jeden z 23
podprocesów (`run-main-13`) zawiesił się przy shutdownie po zapisaniu PNG;
ponowny pełny przebieg 20/20 oraz 40 dodatkowych przebiegów kontrolnych
zakończyły się poprawnie. Zdarzenie nie wystąpiło w testach lifecycle ani
HdRemix; odnotowano je jako potencjalny istniejący race shutdownu poza
delegatem.

## 9. Pliki i commity

* `sources/dxvk-remix`:
  * `src/dxvk/rtx_render/rtx_asset_data_manager.cpp` — naprawa mapowania DDS
    po `releaseSource()` na Linuksie.
  * `src/hdremix-linux/hdremixRenderDelegate.cpp/.h` — obsługa MDL,
    render contexts, fallback rozwiązywania ścieżek assetów, kompletne
    funkcje sceny.
  * `src/hdremix-linux/hdremixRuntime.cpp/.h`, `hdremixTypes.h` — transfer
    GPU/CPU, compose alfy, hot reload, kategorie, cząsteczki, USDG, timingi.
  * `src/dxvk/dxvk_adapter.cpp`, `dxvk_extensions.h`, `dxvk_image.cpp/.h`,
    `src/vulkan/vulkan_loader.h` — eksport pamięci/semarfów Vulkan i
    rozszerzenia external-memory.
* Repozytorium główne:
  * `tools/native/run_hdremix_benchmark.sh`,
    `tools/native/tests/hdremix_benchmark_test.cpp`,
    `tools/tests/hdremix_scene_features_test.py`,
    `tools/tests/hdremix_usdg_test.py`,
    `tools/tests/headless_viewport_probe.py`,
    `docs/etap-v.md`,
    `docs/upstream-kit-viewport-window-teardown.md`.
* `sources/toolkit-remix` nie wymagał zmian w tym etapie (gałąź
  `stage-v-gpu-remaster`, bez niecommitowanych zmian).

## 10. Ograniczenia i uwagi

1. Transfer GPU używa blitu GL do tekstury prezentacyjnej, a nie pełnego
   zero-copy; awaryjny CPU readback jest zawsze dostępny.
2. Parser MDL obsługuje parametry `AperturePBR_*` potrzebne do capture
   i projektów Toolkit; nie jest pełnym kompilatorem/ewaluatorem wyrażeń MDL
   (np. złożone NodeGraphy/wyrażenia nie są wykonywane).
3. Migawka capture zawiera jeden materiał; reszta oświetlenia/materiałów
   sceny pochodzi z oryginalnego runtime.
4. Surowe okna viewportu w jednym procesie nadal mają upstreamowy race
   teardownu Kitu (X11/GLX); StageCraft i testy delegatu są stabilne.
5. Oryginalny runtime wymaga `.dds`; PNG z ComfyUI trzeba ingestować do DDS
   (w tym etapie przez `nvtt_export.exe` pod Wine, ponieważ
   `omni.flux.nvtt.core` na Linuksie próbuje Windowsowego API DLL).
6. Nie publikowano żadnych materiałów NVIDIA ani zmian upstream; wszystko
   pozostało lokalnie w repozytorium i `.data`.
