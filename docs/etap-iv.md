# RTX Remix Linux — etap IV: natywny delegat Hydra HdRemix.so

Raport z czwartego etapu. Uzupełnia `docs/raport-portu-linux.md`,
`docs/native-runtime-milestone-1.md` i `docs/etap-iii.md`. Zawiera wyłącznie
wyniki uzyskane na tej maszynie (RTX 5090, Kit 110.1.1, OpenUSD 25.11,
KDE Plasma / Wayland).

## 1. Stan wyjściowy i zakres

* Gałąź: `stage-iv-hdremix` w repozytorium głównym, `sources/dxvk-remix` i
  `sources/toolkit-remix`; tag `native-runtime-milestone-1` pozostał nietknięty.
* Punkt wyjścia: root `c2767e3`, `sources/dxvk-remix` `0ad8cdc`,
  `sources/toolkit-remix` `6f864ca`.
* Cel etapu: pierwszy rzeczywisty render viewportu RTX Remix Toolkit przez
  natywny delegat Hydry `HdRemixRendererPlugin` połączony z natywnym runtime
  RTX Remix (Vulkan/RTX), bez Omniverse RTX i Pixar Storm.
* Zachowano trzy backendy (`remix`, `storm`, `rtx`) oraz lokalizację PL/EN.

### 1.1. Commity etapu

* `sources/dxvk-remix`: `7f0e49d` — natywny delegat Hydry i warstwa API runtime
  (`src/hdremix-linux/`).
* `sources/toolkit-remix`: `3fa9ea2` — integracja delegata z backendem `remix`,
  rejestracja pluginu, poprawki zapytań i lokalizacji.
* Repozytorium główne: skrypty budowy/wdrożenia, testy, dokumentacja
  i zrzuty.

## 2. Architektura

### 2.1. Delegat i runtime (`sources/dxvk-remix/src/hdremix-linux/`)

* `hdremixPlugin.cpp` — rejestracja `TfType`/`HdRemixRendererPlugin`, eksport
  API C zgodnego z rozszerzeniem Toolkit (`hdremix_*`, `objectpicking_*`,
  `findworldposition_*`).
* `hdremixRenderDelegate.cpp/.h` — delegat `HdRemixRenderDelegate`, prymy
  `HdRemixMesh`, `HdRemixInstancer`, `HdRemixMaterial`, `HdRemixLight`,
  `HdRemixRenderBuffer` i `HdRemixRenderPass`.
* `hdremixRuntime.cpp/.h` — natywny runtime RTX Remix: inicjalizacja
  `DxvkInstance`/`DxvkAdapter`/`DxvkDevice`/`RtxContext`, tworzenie zasobów
  `remixapi` (siatki, instancje, materiały, tekstury, światła), render do
  celu Vulkan i odczyt obrazu.
* `hdremixTypes.h` — typy danych sceny i parametr renderowania.
* `plugInfo.json` — manifest pluginu USD z `LibraryPath: HdRemix.so`.

Render odbywa się przez natywny Vulkan `DxvkDevice` i pipeline RTX Remix.
Wyjście koloru (BGRA8 sRGB) jest odczytywane do bufora Hydry w formacie
`HdFormatUNorm8Vec4` (orientacja dolna→górna), a Hdx przesyła je do HgiGL.
To pierwszy, poprawny funkcjonalnie etap wymiany zasobów przez CPU readback;
bezpośrednia wymiana GPU (Vulkan↔GL bez kopii) pozostaje optymalizacją na
kolejny etap.

### 2.2. Mapowanie USD → Remix

* Geometria siatek (punkty, indeksy, normalne, UV), instancjonowanie
  (`HdInstancer`, puste instancery i niewidocznie prymy nie emitują wywołań
  `DrawInstance`), materiały `UsdPreviewSurface` oraz `UsdUVTexture`
  (albedo, normalna, roughness, metallic, emissive).
* Transformacje USD są transponowane do konwencji Remix; macierze kamery są
  przekazywane w konwencji wierszowej z głębią rzutowania zamienioną
  `[-1,1] → [0,1]`.
* Światła `DomeLight`, `DistantLight`, `SphereLight`, `RectLight`, `DiskLight`
  i `CylinderLight`; kolory i parametry przekazywane przez
  `remixapi_LightInfoUSDEXT`.
* Tekstury PNG/JPEG/BMP/TGA są konwertowane przez `stb_image` do pamięci
  podręcznej KMG (sRGB dla albedo/emissive/dome, liniowo dla
  normal/roughness/metallic); `.dds/.ktx/.kmg` są przekazywane bezpośrednio.
* `DomeLight` bez tekstury nieba otrzymuje generowaną teksturę `white_dome.kmg`,
  ponieważ runtime Remix rasteryzuje kopułę tylko z teksturą; jej radiancja
  uczestniczy w oświetleniu.

### 2.3. Picking, zaznaczenie i pozycja świata

* `objectpicking_request` odczytuje wartość ID piksela z AOV i mapuje ją na
  ścieżkę USD; callback jest rejestrowany przed wykonaniem zapytania, więc
  obsługiwane jest również dokończenie synchroniczne.
* `findworldposition_request` korzysta z AOV
  `REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_WORLD_POSITION_RAW`
  (`Resources::setAovRequests`) i mapuje piksel viewportu na surowy rozmiar
  bufora; zwraca rzeczywistą pozycję świata.
* `objectpicking_highlight` podświetla wskazane ścieżki przez kolizyjne
  wartości ID.
* Puste wyniki wyboru (kliknięcie tła) są poprawnie obsługiwane również przy
  wskaźniku `NULL`.

### 2.4. Integracja z Toolkit (`sources/toolkit-remix`)

* `backend.py`: backend `remix` dostępny na Linuksie po znalezieniu
  `HdRemix.so` w `deps/hdremix` lub w `RTX_REMIX_HDREMIX_DIR`; nowy powód
  niedostępności z naturalnym tłumaczeniem PL.
* `apply_pxr_render_mode()` zapisuje `/pxr/rendermode` przez `set_string`, co
  wymusza zdarzenie zmiany i przełączenie aktywnego silnika `pxr` na
  `HdRemixRendererPlugin`.
* `extension.py`: ładowanie `HdRemix.so`, rejestracja katalogu w
  `PXR_PLUGINPATH_NAME` i w rejestrze pluginów USD; zadanie
  `_sync_pxr_render_mode()` czeka na podłączenie silnika `pxr` i inicjalizuje
  obsługę `extern` (także dla viewportów tworzonych skryptowo).
* `extern.py`: rejestracja callbacków przed wywołaniem natywnym, normalizacja
  nazwy biblioteki w komunikatach, odporność na pusty wynik pickingu.
* `extension.toml` (oraz `lightspeed.trex.schemas`): ścieżki środowiskowe
  `${app}/../exts/<extension>/deps/hdremix`, spójne dla układu pakietu Kitu;
  poprawka dotyczy obu platform i zachowuje układ Windows.
* `lightspeed.l10n`: dodano nowy tekst źródłowy i polskie tłumaczenie;
  audyt: 1576/1576 (100,0%), 0 błędów placeholderów.

### 2.5. Narzędzia i skrypty

* `tools/native/build_hdremix_plugin.sh` — budowa `HdRemix.so` z archiwum
  `libdxvk_native.a`, bibliotek USD i `usdg.so`.
* `tools/native/install_hdremix_toolkit.sh` — wdrożenie pluginu do pakietu
  `lightspeed.hydra.remix.core`, podłączenie tej samej instancji `usdg.so`
  (wspólny i-węzeł, brak podwójnej rejestracji `TfType`) oraz korekta
  `plugInfo.json`.
* `tools/native/build_usd_plugins.sh` — symlinkowanie `usdg.so` zamiast kopii.
* `tools/native/tests/hdremix_plugin_test.cpp` +
  `tools/native/run_hdremix_plugin_tests.sh` — samoistny test delegatu
  (rejestracja, render, 5 cykli życia, zapytania świata i pickingu).
* `tools/tests/hdremix_integration_test.py` — integracja w Toolkit: render,
  edycje materiału i transformacji, picking, zapytanie o pozycję, podświetlenie,
  resize, zmiana sceny, tekstura PNG.
* `tools/tests/hdremix_stagecraft_test.py` — pełny przepływ StageCraft
  (SetupUI, edycja sceny, resize, zmiana projektu, picking/przyciąganie
  manipulatorem, podświetlenie, ukrycie/ponowne pokazanie viewportu).
* `tools/native/remix_offscreen_render.cpp` — usunięto zapisy poza zakres
  `remixapi_Transform` (`matrix[3][3]`; macierz ma rozmiar 3×4).

## 3. Wyniki działania

### 3.1. Render w Toolkit (backend `remix`)

* Viewport używa silnika `pxr` i trybu `HdRemixRendererPlugin`.
* Zrzuty: `docs/zrzut-hdremix-stagecraft.png` (StageCraft, scena z kulą) oraz
  `docs/zrzut-hdremix-tekstura.png` (siatka z teksturą PNG, widoczne 3679
  próbki chromatyczne w teście).
* Edycja materiału, transformacji, zmiana sceny i rozmiaru viewportu zmieniają
  renderowany obraz; picking zwraca ścieżkę USD, zapytanie zwraca pozycję
  świata; podświetlenie zaznaczenia zmienia obraz.
* Backend `remix` renderuje przez nasz runtime; Storm i Omniverse RTX nadal
  działają (osobne zrzuty i testy w sekcji 4).
* Uruchomienie GUI na KDE Plasma/Wayland z backendem `remix` kończy się
  poprawnie (`app ready`, brak błędów).

### 3.2. Cykl życia

* Test izolowany `run_hdremix_plugin_tests.sh`: 5 kolejnych cykli
  delegata/runtime w jednym procesie, każdy z renderem i korektą AOV;
  ostatni cykl wykonuje zapytanie o pozycję świata i picking (`PROBE queries OK`).
* Test runtime lifecycle: `cycles` 100+1, `active-workers`, `concurrent-shutdown`
  — wszystkie OK, brak błędów walidacji Vulkan.
* StageCraft: ukrycie i ponowne pokazanie viewportu zachowuje delegata HdRemix
  i renderuje obraz.

## 4. Testy regresji (wyniki końcowe)

| Test | Wynik |
| --- | --- |
| `tools/native/run_posix_tests.sh` | 155/155, 0 błędów |
| `tools/native/run_runtime_lifecycle_tests.sh` | cycles (100+1), active-workers (5), concurrent-shutdown (2) — OK |
| `tools/native/run_offscreen_regression.sh` | 20/20 przebiegów identycznych (SHA-256 `805a1bb8…`), porównanie z referencją etapu III exact=1, walidacja Vulkan 0 błędów |
| `tools/native/run_hdremix_plugin_tests.sh` | 5 cykli, `queries OK`, `errors_clean=1` — OK |
| `tools/tests/hdremix_integration_test.py` (remix) | `PROBE PASS` |
| `tools/tests/hdremix_stagecraft_test.py` (remix) | `PROBE PASS` |
| `tests-lightspeed.hydra.remix.core.sh` | 45/45 |
| `tests-lightspeed.l10n.sh --no-window` | 18/18 |
| `tests-lightspeed.trex.schemas.sh --no-window` | 23/23 |
| `tests-lightspeed.trex.viewports.shared.widget.sh --no-window` | 63/63 |
| `tests-lightspeed.trex.viewports.manipulators.sh --no-window` | 56/56 |
| `tools/l10n/audit.py --fail-on-missing` | 1576/1576 (100,0%), 0 błędów |
| `tools/tests/l10n_test.py` (PL) | `PROBE PASS` |
| `tools/tests/rtx_scene_test.py` (storm / remix / rtx) | wszystkie 3 renderują obrazy (138 KB / 225 KB / 1,76 MB) |
| `tools/run-toolkit.sh --headless` (PL i EN, storm) | `app ready`, brak błędów |
| `tools/build.sh` / `build_hdremix_plugin.sh` / `build_offscreen_render.sh` | kompilacja i linkowanie OK |

## 5. Znane ograniczenia i uwagi

1. **Readback przez CPU** — wymiana obrazu Vulkan→Hydra/HgiGL używa kopii do
   pamięci hosta; bezpośrednie współdzielenie zasobów GPU nie zostało jeszcze
   włączone (zgodnie z zakresem etapu IV dopuszczającym początkowo kopię przez CPU).
2. **Platforma** — `HdRemix.so` jest budowany wyłącznie na Linuksie; kod
   Windows (`HdRemix.dll`, backend `remix` na `win32`) nie został usunięty
   ani zmieniony w sposób łamiący kompatybilność.
3. **Wielokrotne tworzenie/niszczenie surowych okien viewportu w trybie
   headless Kitu** — zaobserwowano sporadyczny błąd Kitu/GTK-GLX
   (`pthread_mutex_clocklock_common` / SIGSEGV w `omni.ui.scene.so`) przy
   niszczeniu i ponownym tworzeniu okna viewportu w jednym procesie headless;
   występuje również z backendem `storm` i nie jest związany z HdRemix.
   Cykl życia delegata/runtime jest weryfikowany deterministycznie przez test
   izolowany (5 cykli) oraz przez ukrycie/pokazanie viewportu StageCraft.
4. **Tekstury** — konwersja PNG/JPEG/BMP/TGA odbywa się do pamięci podręcznej
   KMG w katalogu tymczasowym; nie wszystkie formaty egzotyczne są obsługiwane.
5. **DLSS / NGX / NRC** — na Linuksie pozostają wyłączone (brak binariów
   NVIDIA dla tych warstw), zgodnie z wcześniejszymi etapami.

## 6. Podsumowanie statusu

| Funkcja | Status |
| --- | --- |
| Natywny runtime RTX Remix (Vulkan) | działa, render offscreen i w Toolkit |
| `HdRemix.so` / `HdRemixRendererPlugin` | **działa** — render viewportu w Toolkit |
| Backend `remix` w Toolkicie | **działa** (native Runtime, nie Omniverse RTX/Storm) |
| Backend `storm` / `rtx` | zachowane, działają |
| Geometria, instancje, materiały, tekstury PNG, kamery, światła | działa |
| Picking, zapytanie o pozycję świata, podświetlenie, manipulatory | działa |
| Aktualizacje sceny, resize, zmiana projektu, cykl życia delegata | zweryfikowane |
| Lokalizacja PL/EN | 100% (1576/1576) |
| Bezpośrednia wymiana GPU (bez readbacku CPU) | do optymalizacji w kolejnym etapie |
