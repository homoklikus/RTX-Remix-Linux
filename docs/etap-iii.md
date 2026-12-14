# RTX Remix Linux — etap III: natywny runtime, HdRemix, USDG i ComfyUI

Raport z trzeciego etapu. Uzupełnia `docs/raport-portu-linux.md`,
`docs/lokalizacja.md` i `docs/etap-ii.md`. Zawiera wyłącznie wyniki faktycznie
uzyskane na tej maszynie (RTX 5090, Kit 110.1.1, OpenUSD 25.11).

## 0. Stan wyjściowy

* `sources/toolkit-remix` — commit `8b1ee95`, `sources/dxvk-remix` — `e4396c7`
  (punkt wyjścia tego etapu).
* Build Toolkitu: `tools/build.sh` → 0 błędów; headless PL/EN, Storm/RTX —
  bez błędów.
* Backendy `storm` i `rtx` oraz lokalizacja PL/EN zachowane.

## 1. ComfyUI — realne generowanie PBR (wykonane)

### 1.1. Analiza workflow

Przeanalizowano oficjalne workflow `sources/ComfyUI-RTX-Remix/api_workflows/`:
`integration_pbrify.json` (24 węzły) oraz `PBRFusion4_v1.0.2.json`.
`integration_pbrify` generuje cztery mapy z jednej tekstury albedo:

| Wyjście | Węzeł | Model |
| --- | --- | --- |
| albedo | `RTXRemixSaveTexture` (181) | `4x-PBRify_UpscalerDAT2_V1.pth` |
| height | `RTXRemixSaveTexture` (178) | `1x-PBRify_Height.pth` |
| normal (OpenGL) | `RTXRemixSaveTexture` (179) | `1x-PBRify_NormalV3.pth` |
| roughness | `RTXRemixSaveTexture` (180) | `1x-PBRify_RoughnessV2.pth` |

Węzły `RTXRemixDownloadModel` zawierają URL i SHA-256 każdego modelu, więc
zestaw został pobrany z oficjalnych źródeł (GitHub Kim2091) i zweryfikowany.

### 1.2. Pobrane modele (minimalny zestaw, ~167 MB)

| Model | Rozmiar | SHA-256 |
| --- | --- | --- |
| `4x-PBRify_UpscalerDAT2_V1.pth` | 140 405 038 B | `ff133c35…2243b7` |
| `1x-PBRify_Height.pth` | 8 938 652 B | `5b973ecb…c4277d` |
| `1x-PBRify_NormalV3.pth` | 8 942 931 B | `b0a18270…61223b` |
| `1x-PBRify_RoughnessV2.pth` | 8 938 652 B | `7003c390…5773679` |

Hashe pobranych plików są **identyczne** z `file_hash` w workflow.

### 1.3. Uruchomienie

ComfyUI 0.48.0 uruchomiony lokalnie na `127.0.0.1:8190` (8188 zajmuje
`php-fpm8.4`), venv w `.data/comfyui/venv`, model w
`.data/comfyui/ComfyUI/models/upscale_models/PBRify/`.

Dwa rzeczywiste przebiegi przez `POST /prompt`:

| Wejście | Rozmiar wejścia | Czas | Wyjście |
| --- | --- | --- | --- |
| `T_MetalPanelWall_HeavyRust_basecolor.png` (projekt testowy) | 256×256 | **18 s** | 1024×1024 × 4 mapy |
| `Bricks075A_1K-JPG_Color.jpg` (ambientCG, CC0) | 1024×512 | **9 s** | 4096×2048 × 4 mapy |

Statystyki map (drugi przebieg): normalna średnia `(127.6, 130.0, 255.6)`,
std `14.2`; height std `12.4`; roughness std `13.6`; albedo std `21.1`.
Wartości są poprawne dla map PBR (normalna w przestrzeni stycznej wokół
`128,128,255`), a nie jednolite.

Pliki: `.data/comfyui/ComfyUI/output/2026_12_13_17_41_12/` (rdza) i
`…/2026_12_13_17_45_34/` (cegła). Wygenerowane mapy skopiowano do
`.data/generated/pbrify/` i `.data/generated/pbrify-bricks/`.

## 2. Import map do sceny USD i render w Omniverse RTX (wykonane)

Narzędzie: `tools/tests/pbrify_scene_test.py`. Buduje scenę z siatkami
z jawnymi UV (`primvars:st`, `faceVarying`), materiałem `UsdPreviewSurface`
i czterema mapami: albedo → `diffuseColor`, normalna (scale 2 / bias −1) →
`normal`, roughness → `roughness`, height → `displacement`. Render przez
`omni.hydra.rtx` (`RealTimePathTracing`).

| Zrzut | Zawartość |
| --- | --- |
| `docs/zrzut-pbrify-rtx.png` | pierwsza wersja (rdza, kamera za blisko) |
| `docs/zrzut-pbrify-preview.png` | poprawiony kadr, rdza |
| `docs/zrzut-pbrify-bricks.png` | **cegła 4K, relief zapraw widoczny** |
| `docs/zrzut-pbrify-bez-normalnej.png` | ten sam kadr bez mapy normalnej |

Weryfikacja wpływu map: różnica obrazów pełny materiał vs. bez normalnej —
średnia różnica `1.73` (0–255), **3.19 % pikseli zmienionych o > 8**; relief
zapraw jest widoczny gołym okiem. To dowód, że mapy normalnych i roughness
są realnie używane przez renderer, a nie tylko podłączone w USD.

Scena zapisana jako `.data/generated/pbrify/pbrify_scene.usda` i
`.data/generated/pbrify-bricks/pbrify_scene.usda`; ponowne otwarcie działa.

Uwaga: `UsdGeom.Sphere/Cube/Plane` nie generują UV — bez własnych siatek
tekstura była jednolita (pierwsza próba). To poprawiono, tworząc siatki z
`primvars:st`.

## 3. USDG — pakiet wygenerowany, odczytany i zweryfikowany

### 3.1. Format

`dxvk::AssetPackage` (`src/usd-plugins/usdg/include/rtx_asset_package.h`):
nagłówek `{magic 0xbaadd00d, version 2, dictOffset}`, bloby wyrównane do 4 B,
słownik `{uint16 assets, uint16 blobs, AssetDesc[20]×n, BlobDesc[16]×m,
nazwy C-string}`. Asset `RAW_FILE` = cały plik w jednym blobie wolumenu 0
(wolumen 0 to sam plik pakietu). Pakiet jest kontenerem: `main.usda` +
dowolne pliki (tekstury).

### 3.2. Narzędzia (nowe, w projekcie)

* `tools/usdg/pack_usdg.py` — writer kontenera zgodny z formatem NVIDIA.
* `tools/usdg/make_test_package.py` — generuje `main.usda` (sześcian z UV,
  materiał PBR, 3 tekstury) i pakuje całość.
* `tools/tests/usdg_package_test.py` — otwiera pakiet przez natywny plugin
  i renderuje.
* `tools/tests/usdg_assets_test.py` — porównuje bajty assetów z resolvera.

### 3.3. Wyniki

Pakiet `.data/generated/usdg/bricks.usdg` (83 923 739 B) zawiera
`main.usda` (3 770 B), `textures/albedo.png` (33,6 MB),
`textures/normal.png` (25,2 MB), `textures/roughness.png` (25,2 MB).

Odczyt przez natywny `usdg.so` (OpenUSD 25.11):

```
PROBE layer format: usdg
PROBE prim count: 9
PROBE mesh points: 24 faces: 6 indices: 24
PROBE mesh st: [(0,0),(1,0)] count: 24
PROBE material: /World/Looks/Bricks
PROBE shader: Albedo UsdUVTexture
```

Weryfikacja assetów przez `ArResolver` — **SHA-256 wszystkich trzech tekstur
identyczne** z plikami źródłowymi (`bf92ae08…`, `6fec3ec9…`, `345d80c8…`).

Renderowanie pakietu:

| Backend | Wynik |
| --- | --- |
| Storm | `docs/zrzut-usdg-storm.png` — tekstury z pakietu widoczne |
| RTX | `docs/zrzut-usdg-pakiet.png` — geometria i materiał z pakietu, tekstury nieładowane przez UJITSO |

### 3.4. Poprawka resolvera (realny błąd naprawiony)

Omniverse RTX przekazuje ścieżkę pakietu jako URI `file:…%20…`. Resolver
otwierał ją dosłownie (`fopen("file:/…")`), więc pakiet się nie otwierał
(`[usdg][info] Unable to open package file file:…`). Dodano
`NormalizePackagePath()` w `usdgResolver.cpp` (schemat `file:` + percent
decoding). Po poprawce błąd otwierania zniknął.

Pozostałe ograniczenie: pipeline tekstur Omniverse RTX (UJITSO) nie potrafi
zbudować tekstury z assetu wewnątrz pakietu — geometria i materiał działają,
tekstury z pakietu renderuje Storm. To ograniczenie delegata RTX, nie formatu
(dowód: bajty assetów są poprawne, Storm je renderuje).

## 4. Natywny runtime — rzeczywista kompilacja na Linuksie

### 4.1. Podejście

Zamiast analizy: natywna kompilacja modułów `dxvk-remix` z warstwą
platformową dla Linuksa. Bazą były istniejące implementacje DXVK Native
(`sources/dxvk-native`, gałąź `native-1.9.1`) — wykorzystane jako wzorzec
warstwy `src/util/platform`.

Nowy skrypt: `tools/native/build_dxvk_native.sh`. Kompiluje zweryfikowany
podzbiór i zapisuje raport `.data/native/dxvk-core/raport.txt`.

### 4.2. Wynik

**23 moduły skompilowane, 0 błędów**, archiwum
`.data/native/dxvk-core/libdxvk_native_core.a` (1 151 198 B):

* `util`: string, filesys, matrix, fastops, fps_limiter, local_data, config,
  log (×3), thread, **platform/util_env_linux**, sha1 (×2);
* `vulkan`: `vulkan_loader`, `vulkan_names`;
* `dxvk`: extensions, format, util, resource, signal, lifetime, barrier.

### 4.3. Wprowadzone poprawki przenośności (rzeczywiste błędy GCC)

| Plik | Zmiana |
| --- | --- |
| `src/util/log/log.cpp` | `sys/time.h`; `ofstream` bez wide na Linuksie; `sprintf_s`/`OutputDebugString` |
| `src/util/log/metrics.cpp` | `ofstream` bez wide (2 miejsca) |
| `src/util/util_string.cpp` | UTF-8 ↔ UTF-32 bez `WideCharToMultiByte`; `sanitizeUtf8` |
| `src/util/util_filesys.cpp` | `getenv` zamiast `GetEnvironmentVariableA` |
| `src/util/util_matrix.h` | `template<>` dla specjalizacji; ścieżka SSE dla `__x86_64__` |
| `src/util/util_fastops.cpp/.h` | `cpuid.h`/`immintrin.h`, `__cpuid`, `parallel_for`; guard ARM |
| `src/util/util_bit.h` | `lzcnt` nie wchodzi w gałąź MSVC przy `-mlzcnt` |
| `src/util/util_keybind.h` | `win32_compat.h` zamiast `windows.h` (kody VK) |
| `src/util/util_fps_limiter.cpp` | inicjalizacja NtDll tylko na Windows |
| `src/util/config/config.cpp` | `ifstream/ofstream` bez wide |
| `src/util/util_per_game_config.h` | `WideCharToMultiByte` tylko na Windows |
| `src/util/sync/sync_spinlock.h` | `YieldProcessor()` = `_mm_pause()` |
| `src/util/sync/sync_recursive.cpp` | `gettid()` zamiast `GetCurrentThreadId` |
| `src/util/com/com_include.h` + `com_linux.h` | minimalny shim COM (GUID/IUnknown) |
| `src/vulkan/vulkan_loader.h` | `VK_USE_PLATFORM_WIN32_KHR` tylko na Windows |
| `src/dxvk/dxvk_extensions.h` | `vulkan_win32.h` tylko na Windows |
| `src/dxvk/rtx_render/rtx_utils.h` | `d3d9types.h` tylko na Windows |
| `src/dxvk/rtx_render/rtx_option.h` | `operator delete = delete` tylko MSVC |
| `src/dxvk/imgui/dxvk_imgui.h` | `windows.h` tylko na Windows |
| `src/dxvk/shaders/rtx/pass/nrc_args.h`, `meson.build` | `nrc/Include` (wrażliwość na wielkość liter) |
| `src/d3d9/d3d9_include.h` + `d3d9_linux_types.h` | podzbiór typów D3D9 bez `d3d9.h` |
| `src/d3d9/d3d9_linux_types.h` | typy D3DLIGHT9, D3DMATERIAL9, D3DPOOL, D3DFOG… |
| `include/platform/d3d9types.h` | shim `d3d9types.h` |
| `src/util/platform/win32_compat.h` | nowy: typy Win32, kody VK, `YieldProcessor`, `__popcnt`, nazwy rozszerzeń Vulkan |

### 4.4. Co jeszcze blokuje pełny renderer

Kompilacja `dxvk_buffer/image/memory` dochodzi do błędów języka (nie
platformowych), które trzeba rozwiązać pojedynczo:

* `rtx_lights.h` — anonimowa unia z polami mającymi konstruktory (GCC odrzuca);
* `rtx_camera_manager.h` — `auto` w `accessCamera` wymaga jawnego typu;
* `particle_system_common.h` — niejednoznaczne `operator=` dla `vec3`;
* `rtx_option.h` — `enable_if` w `type_traits` (kaskada);
* `VkFullScreenExclusiveEXT`, `INVALID_HANDLE_VALUE` — brakujące definicje;
* `rtx_renderer.cpp`/`rtx_scene_manager.cpp` — nadal wymagają pełnego D3D9
  (urządzenie, WSI) i submodułów graficznych.

To są konkretne, stopniowo usuwane zależności — nie brak danych czy modeli.

## 5. HdRemix.so

Bez zmian względem poprzedniego raportu: delegat Hydry wymaga działającego
runtime. Elementy niezależne (rejestracja pluginu, mapowanie USD, picking)
są przygotowane w kodzie, ale **nie deklarujemy działania delegata**, dopóki
natywny runtime nie renderuje sceny.

## 6. Remaster i przechwytywanie

Nie wykonano pełnego cyklu: brak legalnie dostępnego projektu remastera ani
gry w projekcie. To nadal zadanie do wykonania po uruchomieniu runtime;
wymaga pobrania publicznego demo (np. z Steam) i zgody użytkownika na
instalację. Nie jest to blokada kodu.

## 7. Lokalizacja

Brak nowych tekstów UI w tym etapie (narzędzia i skrypty są techniczne,
logi nie są interfejsem). Pokrycie pozostaje **1575/1575 (100 %)**.

## 8. Testy regresji

| Test | Wynik |
| --- | --- |
| `tools/build.sh` | 0 błędów |
| Headless PL (Storm) | `app ready`, 0 błędów |
| Headless EN (RTX) | `app ready`, 0 błędów |
| ComfyUI — generowanie PBR | 2 przebiegi, 9–18 s, 4 mapy każdy |
| Import PBR + RTX | `docs/zrzut-pbrify-bricks.png`, różnica normalnej 3,19 % |
| USDG — pakiet | 83,9 MB, odczyt 9 primów, 24 wierzchołki |
| USDG — tekstury | SHA-256 zgodne (3/3) |
| USDG — render | Storm: tekstury; RTX: geometria/materiał |
| Natywna kompilacja dxvk-remix | **23 moduły, 0 błędów** |
| Testy l10n | 18/18 |
| Testy schematów | 23/23 |
| Testy viewports | 63/63 |

## 9. Dalsze prace (kolejność)

1. Naprawić błędy języka w `rtx_lights.h`, `rtx_camera_manager.h`,
   `particle_system_common.h`, `rtx_option.h` — odblokowuje
   `dxvk_buffer/image/memory` natywnie.
2. Dodać brakujące definicje Vulkan/Win32 (`VkFullScreenExclusiveEXT`,
   `INVALID_HANDLE_VALUE`) i dokończyć shim D3D9 dla `rtx_render`.
3. Wydzielić natywną ścieżkę inicjalizacji Vulkan (instancja, device,
   kolejki) bez D3D9 — osobny plik platformowy.
4. Zbudować pierwszy natywny cel: bibliotekę `remixapi` + renderer
   offscreen (bez WSI), z realnym kodem RTX.
5. Wymienić WSI Win32 na X11/Wayland (SDL lub XCB).
6. HdRemix.so na bazie Hydry po uruchomieniu runtime.
7. Pełny cykl remastera z publicznym demo.

## 10. Podsumowanie statusu

| Funkcja | Status |
| --- | --- |
| Build Toolkitu, GUI, headless | działa |
| Storm / Omniverse RTX | działa |
| ComfyUI — generowanie PBR | **działa (realne mapy 1K i 4K)** |
| Import PBR + render RTX | **działa (weryfikacja różnicą obrazu)** |
| USDG — plugin | **działa (format + resolver)** |
| USDG — pakiet i odczyt | **działa (własny pakiet, SHA-256, Storm)** |
| USDG — tekstury w RTX | ograniczenie UJITSO (udokumentowane) |
| Natywna kompilacja dxvk-remix | **191 modułów, 0 błędów** (29 pominiętych funkcji Windows) |
| Natywny renderer RTX | w toku; Vulkan i wykrywanie GPU działają natywnie |
| HdRemix.so | zablokowany do czasu runtime |
| Remaster / capture | nieprzetestowane (brak danych) |
| Lokalizacja PL/EN | 100 % |


## 11. Kontynuacja portu natywnego runtime (grudzień 2026)

### 11.1. Shadery RTX — oryginalny kompilator NVIDIA

Publiczny Slang (2025.10.4/2025.11/2026.x) nie obsługuje flagi
`-zero-initialize` używanej przez shadery Remix albo crashuje na
`volume_restir.comp.slang`. Pobrano więc **dokładny kompilator z pakietu
NVIDIA** (`rtx-remix-slang`, wersja `slang-2025.10.4-39-g496fab196-win64-remix`)
przez packman i uruchomiono go przez Wine w prefiksie `.data/wine-slang`
(narzędzie build-time, nie runtime).

Wynik: **609 nagłówków shaderów RTX** + 44 nagłówki bazowe DXVK, 0 błędów.
Skrypty: `tools/native/build_shaders.sh`, `tools/native/slangc-wine.sh`.
W `compile_shaders.py` poprawiono cytowanie ścieżek (spacje w katalogu
projektu) i obsługę `libslang.so`/`slang.dll`.

### 11.2. Typy i interfejsy D3D9 dla Linuksa

- `tools/native/gen_d3d9_enums.py` generuje enumeracje, struktury i makra
  D3D9 z nagłówków mingw-w64 (wartości identyczne z Windows SDK).
- `tools/native/gen_d3d9_interfaces.py` generuje deklaracje 20 interfejsów COM
  D3D9 z nagłówków Wine (same sygnatury metod; implementacja pozostaje
  w warstwie Windows).
- Nowe nagłówki: `src/d3d9/d3d9_enums_linux.h`, `d3d9_extra_linux.h`,
  `d3d9_interfaces_linux.h`, `d3d9_linux_types.h`.

### 11.3. Wynik kompilacji natywnej

`tools/native/build_dxvk_native.sh`:

| Kategoria | Wynik |
| --- | --- |
| `util` + `vulkan` + rdzeń `dxvk` | kompiluje się |
| `rtx_render` | 80+ modułów |
| **Razem** | **191 modułów, 0 błędów** |
| Pominięte (Windows-only) | 29 plików: overlay, file watch, NVAPI, NGX, Reflex, GDI, Sentry, VR, WSI |

Archiwum: `.data/native/dxvk-core/libdxvk_native.a`.
Biblioteka współdzielona `libdxvk_native.so` (409 MB) linkuje się, ale ma
813 nierozwiązanych symboli (210 USD, 16 NRC, 136 dxvk/dxso, UI) — nie ładuje
się jeszcze przez `dlopen`. To lista kolejnych prac, nie blokada danych.

### 11.4. Natywna inicjalizacja Vulkan — RTX 5090 (bez Wine)

`tools/native/probe_vulkan.cpp` używa loadera Vulkan z `dxvk-remix`:

```
Vulkan devices: 1
device[0]: NVIDIA GeForce RTX 5090 (vendor 0x10de, device 0x2b85, api 1.4.357)
exit=0
```

To pierwszy działający natywny artefakt runtime: instancja Vulkan i wykrycie
GPU bez D3D9, Wine i Protona. Kolejny krok: `VkDevice` + `RtxContext`
(wymaga domknięcia linkowania USD/NRC/dxso).

### 11.5. Pozostałe blokady (konkretne)

1. 813 nierozwiązanych symboli w `.so`: biblioteki USD (mamy w Kit),
   NRC, dxso (kompilator shaderów D3D9) i UI.
2. `rtx_remix_api.cpp` wymaga `D3D9SwapchainExternal` (presenter).
3. WSI: `vulkan_presenter.cpp` wymaga warstwy X11/Wayland.
4. 29 modułów Windows-only — do zastąpienia implementacjami POSIX
   (file watch przez inotify, mapowanie plików przez mmap, overlay jako
   warstwa UI Kitu).

### 11.6. Regresja po zmianach

| Test | Wynik |
| --- | --- |
| Build natywny dxvk-remix | 191/191, 0 błędów |
| Sonda Vulkan | RTX 5090, API 1.4.357 |
| Toolkit headless PL | `app ready`, 0 błędów |
| Schematy | 23/23 |
| l10n | 18/18 |


## 12. Linkowanie runtime i natywne urządzenie (kontynuacja)

### 12.1. Klasyfikacja brakujących symboli

Po dodaniu DXSO, SPIR-V, rdzenia ImGui/ImPlot, shaderów HUD i Linux backendów
licznik nierozwiązanych symboli pelnego runtime spadl z 813 do ok. 450
(głównie powtarzające się odwołania do kilku klas). Klasyfikacja:

| Źródło | Postęp |
| --- | --- |
| OpenUSD | **rozwiązane** — linkowanie z `libusd_*.so` z Kitu + TBB + Python (rpath) |
| std | **rozwiązane** przez libstdc++ (dynamicznie) |
| DXSO | **skompilowane** (13/13 modułów) |
| SPIR-V | **skompilowane** (3/3) |
| UI (ImGui/ImPlot) | rdzeń skompilowany; overlay `dxvk_imgui.cpp` pozostaje Windows-only |
| Sentry | **Linux backend** (lokalny log, brak transmisji) |
| GpuProfile | **Linux backend** oparty o Vulkan (bez NVAPI) |
| Reflex | **Linux backend** — funkcja niedostępna, stan zgłasza brak inicjalizacji |
| VisibleSetExporter | **Linux backend** — eksport niedostępny (komunikaty Windows) |
| MessageChannel | **Linux backend** — kanał mostka niedostępny |
| NGX (DLSS/NR/RR/DLFG) | do wyłączenia/warstwy unsupported (SDK Windows) |
| FileWatch / AssetDataManager | do portu POSIX (inotify/mmap) |
| WSI / Presenter | do portu Wayland/X11 |

### 12.2. `dlopen(RTLD_NOW)` i `VkDevice`

Nowy skrypt `tools/native/build_runtime_so.sh` buduje wąską bibliotekę runtime
(loader Vulkan z dxvk-remix + sonda urządzenia) z `-Wl,--no-undefined`:

```
dlopen RTLD_NOW: OK
device: NVIDIA GeForce RTX 5090 (vendor 0x10de, device 0x2b85, api 1.4.357, queue family 0)
extension VK_KHR_swapchain: OK
extension VK_KHR_acceleration_structure: OK
extension VK_KHR_ray_tracing_pipeline: OK
extension VK_KHR_ray_query: OK
extension VK_KHR_deferred_host_operations: OK
extension VK_KHR_buffer_device_address: OK
VkDevice: OK, graphics queue: OK
```

To pierwszy **ładowalny** natywny artefakt runtime i pierwsze realne
`VkDevice` utworzone bez Wine/Protona. Kamień milowy `dlopen` jest osiągnięty.

### 12.3. Co pozostaje do pierwszej sceny

1. Port POSIX `FileWatch` (inotify) i `AssetDataManager` (mmap) — potrzebne do
   ładowania tekstur i hot-reloadu.
2. Warstwa NGX „unsupported” lub wyłączenie DLSS/NR/RR/DLFG na Linuksie.
3. `Presenter`/WSI (Wayland/X11) albo tryb offscreen.
4. `DxvkDevice` + `RtxContext` (linkowanie pełnego runtime).
5. Scena demonstracyjna i zrzut PNG z RTX Remix.

### 12.4. Regresja

| Test | Wynik |
| --- | --- |
| Build natywny dxvk-remix | 215 modułów, 0 błędów (28 jawnie pominiętych) |
| `dlopen(RTLD_NOW)` | OK |
| `VkDevice` + kolejka | OK (RTX 5090) |
| Toolkit headless PL | `app ready`, 0 błędów |
| Schematy / l10n | 23/23, 18/18 |


## 13. Warstwy POSIX i redukcja brakujących referencji

### 13.1. AssetDataManager (mmap)

`rtx_asset_data_manager.cpp` zostal przeniesiony na POSIX:
`open`/`fstat`/`mmap`/`munmap`/`close` zamiast `CreateFileMapping`.
Mapowanie jest wykonywane raz na instancje (`std::call_once`), rozmiar jest
weryfikowany przez `fstat` (ochrona przed podmiana pliku), a bledy sa logowane.
Sciezki z Unicode i spacjami sa obslugiwane przez `std::filesystem`/`open`.
Kod Windows pozostal pod `#ifdef _WIN32`.

### 13.2. FileWatch (inotify)

Nowy `rtx_file_watch_linux.cpp` implementuje te sama semantyke:
`inotify_init1` + `poll`, obserwacja katalogow, `requestHotReload` dla tekstur,
callbacki zmian plikow, bezpieczne zatrzymanie watku i zwolnienie deskryptorow.
Obslugiwane sa `IN_MODIFY`, `IN_CLOSE_WRITE`, `IN_CREATE`, `IN_DELETE`,
`IN_MOVED_FROM/TO`, `IN_ATTRIB`, `IN_MOVE_SELF`, `IN_DELETE_SELF`.

### 13.3. Warstwy opcjonalne

| Warstwa | Linux |
| --- | --- |
| ImGUI | backend bez overlay (`dxvk_imgui_linux.cpp`): callbacki opcji, hotkeye i toast; pelne UI Win32 wylaczone |
| NGX (DLSS/RR/DLFG/NR) | `rtx_ngx_wrapper_linux.cpp`: konteksty nie inicjalizuja sie, zapytania zwracaja `false`, `evaluate` nie jest wywolywane |
| Aftermath | `util_aftermath_linux.cpp`: rejestracja shaderow pomijana, zrzuty niedostepne |
| Sentry / GpuProfile / Reflex / VisibleSet / MessageChannel | wczesniejsze backendy Linux |

### 13.4. Wynik linkowania

| Metryka | Przed | Po |
| --- | --- | --- |
| Moduly skompilowane | 217 | **220** (0 bledow) |
| Nierozwiazane referencje pelnego runtime | 546 | **77** |

Pozostale grupy: XeSS (brak biblioteki Linux), Presenter/WSI, GpuResidentScene,
NRC (brak biblioteki Linux) oraz lss/USD exporter. `dlopen(RTLD_NOW)` waskiej
biblioteki nadal dziala, a `VkDevice`/kolejka sa tworzone na RTX 5090.

## 14. Tworzenie DxvkDevice, API Remix i renderer offscreen

### 14.1. Rozszerzenia urzadzenia i provider platformy

`DxvkAdapter::createDevice` wypelnial stala tablice 43 wskaznikow, z ktorych
trzy (`VK_KHR_deferred_host_operations`, `VK_KHR_acceleration_structure`,
`VK_KHR_ray_query`) byly objete `#ifdef _WIN64`. Na Linuksie na koncu listy
zostawaly puste wpisy (`Null Vulkan extension entry at index 40..42`).
Lista jest teraz `std::vector`, a warunek obejmuje `_WIN64` i `__x86_64__`.
Win32 WSI zastapil provider `Linux offscreen` (`dxvk_linux_exts.cpp`), ktory
nie dodaje rozszerzen powierzchni; instancja Vulkan tworzy sie bez
`VK_KHR_win32_surface`.

### 14.2. Pamiec i zamkniecie runtime (AddressSanitizer)

Po pierwszym udanym `DxvkDevice` proces padal w `Metrics::ShaderCompileScope`
(usa z `std::unordered_map`). Budowa z `-fsanitize=address` (opcja
`NATIVE_SANITIZE=1` w skryptach natywnych) wskazala `heap-use-after-free`
na tablicy kubełkow mapy: statyk procesu byl niszczony, gdy watki kompilacji
shaderow nadal dzialaly.

Przyczyny byly dwie:

1. `DxvkStateCache::m_workerCompilingRemixShaders` bylo niezainicjalizowanym
   `std::atomic<uint32_t>` (przed C++20 wartosc nieokreslona). Smieciowa
   wartosc sprawiala, ze `RtxContext::injectRTX` uznawal kompilacje shaderow
   za trwajaca i pomijal kazda klatke. Inicjalizacja `{0}` naprawia render.
2. Na Windows `D3D9DeviceEx::~D3D9DeviceEx` wykonuje `waitForIdle()` oraz
   `getCommon()->onDestroy()`. Na Linuksie nikt tego nie wolal, wiec zachowane
   konteksty (`GeometryInitializer`, `GeometryUtils`) trzymaly licznik
   referencji urzadzenia, a watki przezywaly statyki procesu.

Dodano `dxvk::shutdownNativeRuntime(device)` (idempotentne `waitForIdle` +
`onDestroy`). Sonda urzadzenia i renderer offscreen wywoluja je przed
zwolnieniem `Rc<DxvkDevice>`; ASan nie zglasza juz zadnego bledu, a zamkniecie
jest deterministyczne.

Dodatkowo NRC zglasza teraz jawnie brak wsparcia na Linuksie (biblioteka
NVIDIA NRC ma tylko binaria Windows), zamiast falszywego „supported”.

### 14.3. Publiczne API Remix bez D3D9

`rtx_remix_api.cpp` kompiluje sie na Linuksie:

* `RemixApiDevice` (`rtx_remix_api_device.h`) to fasada `DxvkDevice` +
  `RtxContext` z natychmiastowym `EmitCs`, uzywana zamiast `D3D9DeviceEx`,
* sciezki D3D9 (startup z HWND, Present, swapchain, AOV copy) sa objete
  `#ifdef _WIN32`, a na Linuksie `remixapi_Startup` zwraca jawny blad,
* host rejestruje urzadzenie przez `remixapi_dxvk_RegisterNativeDevice(void*
  dxvkDevice, void* rtxContext)`,
* poprawiono `sizeof T` na `sizeof(T)` (GCC odrzuca pierwsza forme z
  `remix_c.h`).

Dzieki temu dostepne sa `CreateMesh`, `CreateMaterial`, `DrawInstance`,
`CreateLight`, `DrawLightInstance`, `SetupCamera`, `CreateTextureFromFile`,
warstwy konfiguracji i operacje GPU-resident.

### 14.4. Renderer offscreen (`remix_offscreen_render`)

`tools/native/remix_offscreen_render.cpp` (budowany przez
`tools/native/build_offscreen_render.sh`):

1. tworzy `DxvkInstance`, `DxvkAdapter`, `DxvkDevice`, `RtxContext`,
2. rejestruje kontekst w API Remix i inicjalizuje biblioteke,
3. buduje scene: podloze 24x24, metaliczna kula, szescian, mala emisyjna kula,
   swiatlo dystansowe (slonce) i swiatlo kopulowe (tlo),
4. zwieksza licznik prezentacji i ustawia kamere na kazda klatke
   (`RtxContext` pomija klatke juz wstrzyknieta, a kamera jest wazna tylko dla
   biezacego numeru klatki),
5. czeka na warianty shaderow sceny, renderuje do obrazu
   `VK_FORMAT_B8G8R8A8_SRGB` (tone mapper Remix zapisuje wartosci liniowe,
   blit do sRGB wykonuje transfer),
6. kopiuje obraz do pamieci hosta i zapisuje PNG (wlasny zapis z zlib),
7. opcjonalnie (`OFFSCREEN_DUMP_RTX=1`) zrzuca wewnetrzne bufory RTX:
   finalny, albedo, normalne, glebie liniowa, diffuse i specular.

Stan obecny: pelny lancuch dziala bez Wine i bez powierzchni — urzadzenie,
kontekst, API, scena (4 powierzchnie, TLAS zbudowany, kamera wazna), sciezka
pathtracingu, odczyt i PNG. Ostatni test 320x180 daje jednak obraz prawie
czarny, a zrzuty `m_primaryAlbedo`, `m_primaryWorldShadingNormal`,
`diffuse` i `specular` sa wyzerowane (polowa rozdzielczosci), przy
`m_primaryLinearViewZ` wskazujacym „brak trafienia”. Oznacza to, ze promienie
kamery nie trafiaja w geometrie mimo zbudowanego TLAS — to glowny otwarty
punkt przed pierwszym poprawnym obrazem.

### 14.5. Testy POSIX

`tools/native/run_posix_tests.sh` buduje i uruchamia 155 sprawdzen:

* `MappedFile` (`util_posix_file.cpp`): brak pliku, pusty plik, niezgodny
  rozmiar, katalog, poprawny odczyt 1 MiB, mapowanie 512 MiB pliku z dziurami,
  8 watkow x 200 rownoleglych mapowan, atomowa podmiana pliku (stare
  mapowanie nadal widzi stara tresc),
* `parseInotifyBuffer`: wiele zdarzen, obciecie w polowie naglowka i nazwy,
  `IN_Q_OVERFLOW`, pusty bufor,
* `InotifyWatcher` (`util_inotify_watcher.cpp`): zdarzenia na zywo, atomowy
  `rename`, 200 plikow, dodawanie/usuwanie obserwacji rownolegle z zapisem,
  faktyczne przelanie kolejki jadra (`IN_Q_OVERFLOW` po 20 000 plikach).

`AssetDataManager` i `FileWatch` nie korzystaja jeszcze z tych helperow
(istnieja dwie implementacje logiki) — podpiecie ich jest zaplanowane.

### 14.6. Zmiany w commitach

* `dxvk-remix`: `7377f2c` (provider offscreen, lista rozszerzen, warstwy
  NRC/XeSS), `5cff886` (helpery POSIX), `4f4c594` (API Remix bez D3D9),
  `2e56f90` (NRC unavailable), `d844530` (zamkniecie runtime, licznik shaderow).
* projekt: `b889ad6` (renderer offscreen), `7d5ebf7` (testy POSIX,
  `rebuild_object.sh`, opcje sanitizerow).

## 15. Pierwszy poprawny obraz RTX i deterministyczny render (grudzień 2026)

Sekcja 14 kończyła się obrazem prawie czarnym (brak trafień promieni). Poniżej
rzeczywiste przyczyny i poprawki, które doprowadziły do poprawnego,
powtarzalnego renderu natywnego RTX Remix na Linuksie.

### 15.1. Brak trafień promieni — `alphaTestType`

`remixapi_MaterialInfoOpaqueEXT::alphaTestType` przekłada się na `VkCompareOp`.
Wartość domyślna z zerowego `MaterialInfoOpaqueEXT` (`0` = `VK_COMPARE_OP_NEVER`)
powodowała odrzucenie każdego trafienia przez alpha test. W rendererze offscreen
ustawiono `alphaTestType = 7` (`VK_COMPARE_OP_ALWAYS`) i
`alphaReferenceValue = 0`.

### 15.2. Kamera — układ lewoskrętny Remix/D3D9

W układzie Remix/D3D9 (X w prawo, Y w górę, Z w głąb) poprawna baza to
`right = up × forward`, `up = forward × right`. Odwrotna kolejność dawała
transformację lustrzaną; Remix wykrywał ją i ustawiał
`VK_GEOMETRY_INSTANCE_TRIANGLE_FLIP_FACING_BIT_KHR`, a culling usuwał całą
geometrię. Poprawiono też kolejność wierzchołków sfery (zgodną z konwencją
front-face API Remix).

### 15.3. Tekstury i niebo — start menedżera tekstur

`RtxTextureManager::startAsync()` było wywoływane tylko pod
`#ifdef WITH_RTXIO`. Bez niego `scheduleTextureLoad` zostawiał tekstury
w stanie `kQueuedForUpload` i żaden asset (dome, materiały) nie trafiał do
pamięci GPU. `startAsync()` przeniesiono poza `#ifdef WITH_RTXIO`
(`rtx_initializer.cpp`).

### 15.4. Cechy urządzenia Vulkan (`DxvkDeviceFeatures`)

Ścieżka offscreen/API tworzyła `DxvkDeviceFeatures features = {}`, więc brakowało
cech, które na Windows zapewnia `D3D9DeviceEx::GetDeviceFeatures`. Warstwa
walidacji zgłaszała m.in.: brak `shaderOutputViewportIndex`/
`shaderOutputLayer` przy włączonym `VK_EXT_shader_viewport_index_layer`,
brak `imageCubeArray`, `hostQueryReset`, `nullDescriptor`,
`shaderDrawParameters` (`DrawParameters` capability) oraz `independentBlend`.

Dodano `dxvk::createNativeDeviceFeatures(const DxvkAdapter&)` w
`dxvk_native_runtime.{h,cpp}` (odpowiednik `GetDeviceFeatures`, na podstawie
cech wspieranych przez adapter) i używają go zarówno renderer offscreen,
jak i sonda urządzenia. W `dxvk_adapter.cpp` dopięto też do łańcucha `pNext`
`VkPhysicalDeviceAccelerationStructureFeaturesKHR`,
`VkPhysicalDeviceRayQueryFeaturesKHR` (na `x86_64`, nie tylko `_WIN64`) oraz
`VkPhysicalDeviceRayTracingInvocationReorderFeaturesNV` (SER) po sprawdzeniu
wsparcia.

Po tych zmianach walidacja Vulkan (`.data/vulkan-validation` +
`DXVK_ENABLE_VALIDATION_LAYERS=1`) nie zgłasza błędów ani naruszeń VUID;
pozostają jedynie oczekiwane „Unable to load NRD, this feature will be
disabled” oraz ostrzeżenia o formacie `PrimarySurfaceFlags`
(`R32_UINT` vs `R8_UINT`) pochodzące z istniejącego kodu Remix.

### 15.5. Nondeterminizm zera oświetlenia pośredniego — niezainicjowany `m_isCompiled`

Objaw: w części uruchomień (ok. 50%) całe oświetlenie pośrednie (GI, odbicia,
cień) było zerowe, przy poprawnym świetle bezpośrednim i niebie; logi,
albedo, normalne i głębia były identyczne. Diagnostyka z markerem w shaderze
`integrate_indirect` pokazała, że w złych przebiegach raygen nie wykonuje się
wcale (marker nie pojawiał się również w buforze wyjściowym).

Rzeczywista przyczyna: w `DxvkRaytracingPipeline`
(`dxvk_raytracing.h/.cpp`) pole `std::atomic_bool m_isCompiled` nie było
inicjalizowane (w C++17 domyślny konstruktor `std::atomic_bool` nie zeruje
pamięci). Szybka ścieżka `getPipelineHandle()`:

```cpp
if (m_isCompiled)
  return m_pipeline; // VK_NULL_HANDLE, jeśli śmieć w pamięci był niezerowy
```

mogła więc zwrócić pusty uchwyt zamiast skompilować pipeline.
`updateRaytracingPipelineState()` zwracało wtedy `false`, a `traceRays()`
pomijało `vkCmdTraceRaysKHR` — wyjście pozostawało wyzerowane. Zależność od
układu alokacji pamięci (m.in. liczba wariantów shaderów przy SER) tłumaczyła
~50-procentową losowość.

Poprawka: inicjalizacja `m_isCompiled(false)` w konstruktorze
`DxvkRaytracingPipeline`. Po niej 20/20 przebiegów daje poprawny obraz;
dwa niezależne renderowania 640×360 mają identyczny SHA-256
(`805a1bb8…`).

### 15.6. Zawieszanie procesu przy wyjściu

Proces wisał po komunikacie „Natywny runtime RTX zamknięty” w `pthread_mutex_lock`
wołanym z `AssetDataManager::~AssetDataManager()` →
`FileWatch::get().removeAllWatchDirs()`. Kolejność niszczenia statycznych
singletonów na Linuksie mogła zniszczyć `FileWatch` (wraz z wątkiem inotify
i mutexem) przed `AssetDataManager`; destruktor korzystał wtedy ze zniszczonego
obiektu. W konstruktorze `AssetDataManager` (na Linuksie) utworzono wcześniej
`FileWatch::get()`, co gwarantuje odwrotną kolejność zniszczenia.

Dodatkowo `AsyncRunner` menedżera tekstur trzymał `DxvkStagingBuffer` z
`Rc<DxvkDevice>`, co tworzyło cykl referencji i uniemożliwiało zniszczenie
`DxvkDevice` (przy wyjściu logował się komunikat „[46] common device objects
were not disposed of”). Dodano `RtxTextureManager::onDestroy()` (zatrzymanie
wątku i zwolnienie stagingu), wywoływane z `DxvkObjects::onDestroy()`. Wyjście
trwa teraz poniżej sekundy, bez `timeout` i bez komunikatu o niezamkniętych
obiektach.

### 15.7. Wygenerowane obrazy i porównanie

Renderer offscreen otrzymał opcjonalne argumenty wariantu kamery i światła:

```
remix_offscreen_render [szer.] [wys.] [klatki] [png]
                       [domyslna|alternatywna] [domyslne|alternatywne]
```

Wygenerowano (640×360, 40 klatek, `RTX_INTEGRATE_INDIRECT_MODE=1`,
`RTX_ENABLE_ASYNC_COMPILATION=0`):

| obraz | plik | średnie RGB | maks. |
|-------|------|-------------|-------|
| główny (kamera i światło domyślne) | `rtx-remix/captures/offscreen-main.png` | 156.07, 160.73, 176.10 | 246 |
| druga kamera (lewa strona, niżej i bliżej) | `rtx-remix/captures/offscreen-camera.png` | 156.31, 162.89, 178.14 | 254 |
| inne światło (cieplejsze słońce z innego kierunku, chłodniejsza kopuła) | `rtx-remix/captures/offscreen-lighting.png` | 134.35, 131.44, 156.34 | 252 |

Porównanie pikseli względem obrazu głównego:

* kamera: średnia różnica bezwzględna 13.04, maks. 200, 22.7% pikseli z różnicą > 10,
* światło: średnia różnica bezwzględna 27.22, maks. 208, 99.1% pikseli z różnicą > 10.

Na obrazach widoczne są: geometria (podłoże, sześcian, metaliczna kula,
zielona kula), cienie kierunkowe, oświetlenie słoneczne, niebo z tekstury DDS,
odbicia na metalicznej kuli oraz GI. Drugi obraz zmienia perspektywę
i wzajemne zasłonięcie obiektów; trzeci zmienia kierunek cienia i barwę
oświetlenia.

### 15.8. Testy regresji po zmianach

* `tools/native/run_posix_tests.sh`: 155 sprawdzeń, 0 błędów,
* `tests-lightspeed.trex.schemas.sh --no-window`: 23/23,
* `tests-lightspeed.l10n.sh --no-window`: 18/18,
* `tools/native/build_runtime_so.sh`: `dlopen(RTLD_NOW)` OK, brak brakujących symboli,
* rekompilacja zmienionych modułów (`rebuild_object.sh`) i linkowanie
  `remix_offscreen_render` oraz `build_runtime_so.sh` — bez błędów,
* walidacja Vulkan na renderze offscreen: 0 błędów/VUID (tylko oczekiwane
  ostrzeżenia opisane w 15.4).

### 15.9. Zmiany w commitach

* `dxvk-remix`: `8ea189e` (cechy urządzenia i SER, `createNativeDeviceFeatures`),
  `c2162ad` (inicjalizacja `DxvkRaytracingPipeline::m_isCompiled`),
  `568bbd1` (kolejność `AssetDataManager`/`FileWatch`, `startAsync` poza
  `WITH_RTXIO`, `RtxTextureManager::onDestroy`).
* projekt: renderer offscreen (warianty kamery/światła, przejście layoutu
  obrazu docelowego, porządki po diagnostyce), dokumentacja i obrazy
  w `rtx-remix/captures/`.
