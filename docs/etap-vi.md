# RTX Remix Linux — etap VI: stabilizacja, natywny NRD, NGX/DLSS, tekstury, WSI i Toolkit AI

Raport z szóstego etapu. Uzupełnia `docs/etap-v.md`, `docs/etap-iv.md`,
`docs/etap-iii.md` i `docs/native-runtime-milestone-1.md`. Wyniki dotyczą
wyłącznie tej maszyny (RTX 5090, sterownik NVIDIA 620.70.10, Vulkan,
KDE Plasma Wayland + XWayland, Kit 110.1.1, OpenUSD 25.11).

## 1. Stan wyjściowy i zakres

* Gałąź robocza we wszystkich repozytoriach: `stage-vi-nvidia-stability`
  (root, `sources/dxvk-remix`, `sources/toolkit-remix`).
* Etap V zamknięty tagiem `native-remaster-milestone-1`:
  root `bb21dcb`, `dxvk-remix` `e42f935`, `toolkit-remix` `3fa9ea2`.
* Commity etapu VI: root `9994a90` (dokumentacja i narzędzia),
  `sources/dxvk-remix` `b1e9d82`, `sources/toolkit-remix` `73beedc`.
* Zachowano trzy backendy (`remix`, `storm`, `rtx`), PL/EN, ComfyUI, USDG,
  REST/MCP oraz kompatybilność ścieżki Windows (D3D9/D3D11/NVAPI/NVTT —
  nie usuwano plików ani ifdefów Windows).

Zakres etapu:

1. Przyczyna zawieszeń przy shutdownie + automatyczny backtrace wszystkich
   wątków przy timeout.
2. Natywny NRD dla Linuksa z oficjalnych źródeł (realny denoising, nie stub).
3. Natywny NGX/DLSS SR/RR (oraz rozpoznanie FG/MFG/Reflex/NRC/RTXIO/Aftermath/XeSS).
4. Natywny komponent tekstur zamiast `nvtt_export.exe`.
5. Natywna WSI Wayland/X11 + demo okienkowe renderujące scenę RTX Remix.
6. Benchmarki 720p–4K: raw / NRD / DLSS SR / DLSS RR / status FG.
7. Toolkit: wykrywanie GPU, statusy funkcji, zapis ustawień, PL/EN,
   trzy backendy, awaryjny CPU readback i GPU image sharing.
8. Regresja, dokumentacja ograniczeń i lokalne szkice upstream.

## 2. Stabilizacja shutdownu i automatyczny backtrace

### 2.1. Zidentyfikowane przyczyny

1. **`FileWatch` (Linux, inotify)**: wątek sprawdzający używał
   `poll(inotifyFd, timeout)` i nie miał budzika; destruktor ustawiał `stop`
   i czekał na `join`, więc zależnie od `hotReloadRateMs()` (do 10 s) shutdown
   mógł wyglądać na zawieszony. Dodano `eventfd(EFD_NONBLOCK|EFD_CLOEXEC)`:
   destruktor zapisuje `1` i zamyka wątek natychmiast; `poll` obserwuje oba fd.
2. **`NRDContext`**: destruktor niszczył zasoby/pipeliny i zwalniał bibliotekę
   NRD (`FreeLibrary`/`dlclose`), ale **nie wołał `DestroyInstance`** dla
   `m_denoiserInstance` (robił to tylko `release()`). Na Linuksie `dlclose`
   przed zniszczeniem instancji był dodatkowo niebezpieczny. Destruktor niszczy
   teraz instancję przed unloadem (idempotentnie, `release()` też zeruje
   wskaźnik). Opisane jako szkic upstream `issue-14`.
3. **NGX na Linuksie (zewnętrzny sterownik)**: każda inicjalizacja
   `NVSDK_NGX_VULKAN_Init` tworzyła 6 `eventfd` w wątku `rtx-initialize-ngx`,
   których `NVSDK_NGX_VULKAN_Shutdown1` (zwracający sukces) nie zamykał.
   Wykryto przez `strace` + licznik fd w lifecycle: 3 cykle → `fd_delta=18`,
   100 cykli → `fd_delta=600` i wzrost RSS ~206 MiB. W porcie `NGXContext`
   inicjalizuje NGX **leniwie** przy pierwszym `waitForInitialization()`
   (pierwsza klatka/feature), więc cykle tworzenia/niszczenia urządzenia bez
   renderu nie alokują zasobów sterownika; cykle z renderem nadal inicjalizują
   NGX i renderują. Opisane jako szkic upstream `issue-18`.
4. **WSI Wayland FIFO (zewnętrzny sterownik)**: `vkQueuePresentKHR` w trybie
   `VK_PRESENT_MODE_FIFO_KHR` blokował się na pierwszej klatce w
   `wl_display_dispatch_queue`/`poll` (`libnvidia-glcore`, sterownik 620.70.10,
   KDE Plasma Wayland). Demo wybiera na Waylandzie `MAILBOX` z pacingiem 60 Hz
   (FIFO nadal dostępne przez `RTX_WSI_VSYNC=1`); X11 FIFO działa. Opisane jako
   `issue-17`.

### 2.2. Automatyczny backtrace przy timeout

Dodano wspólne narzędzia:

* `tools/native/run_with_backtrace.py` + `tools/native/run_with_backtrace.sh`
  — po przekroczeniu limitu zapisują `<prefix>.bt.txt`
  (`gdb -batch -ex "thread apply all bt 40" -p <pid>`) i
  `<prefix>.threads.txt` (`/proc/<pid>/task/*/{comm,wchan,status}`), kończą
  całą grupę procesów i zwracają kod `124`.
* Wpięto w `run_offscreen_regression.sh`, `run_runtime_lifecycle_tests.sh`,
  `run_hdremix_plugin_tests.sh` (wcześniej tylko `timeout`).

### 2.3. Wyniki po zmianach

| Test | Wynik |
| --- | --- |
| `run_posix_tests.sh` | 155 sprawdzeń, 0 błędów |
| `run_runtime_lifecycle_tests.sh` (`cycles=100`, `context=1`) | `fd_baseline=18`, `fd_final=18`, `fd_delta=0`; RSS 148 632 → 172 420 kB (`+23 788`); 95 unikalnych + 5 ponownie użytych adresów urządzenia; teardowny `101/101` |
| `active-workers` (5 iteracji) | OK, teardowny `5/5` |
| `concurrent-shutdown` (2 urządzenia, 8 wątków) | OK, teardowny `2/2` |
| `run_hdremix_plugin_tests.sh` | 5 cykli, `queries OK`, `errors_clean=1`, `WYNIK: OK` |
| `run_offscreen_regression.sh` | 20/20 identycznych (`d63b4df0…`), 3/3 `exact=1`, walidacja Vulkan 0 błędów |

Logi: `.data/tmp/stage6/run_lifecycle.log`, `run_posix.log`,
`run_plugin_tests.log`, `run_offscreen_regression.log`.

## 3. Natywny NRD

### 3.1. Budowa

Zbudowano `libNRD.so` z oficjalnych źródeł:

* NRD `NVIDIA-RTX/NRD` tag `v4.14.0` (`sources/nrd`), z osadzonymi shaderami
  SPIR-V (`NRD_EMBEDS_SPIRV_SHADERS=ON`, DXIL/DXBC wyłączone),
* DXC v1.10.2611 (`linux_dxc_2026_11_25`, binarka raportuje
  `1.10(5607-b6a4228f)(1.10.2611.19)`),
* ShaderMake commit `674e713091cf76b4b9c9c67eb094ba3fd440f306`,
* MathLib `v11` + patch kompatybilności
  `tools/patches/nrd-4.14.0-mathlib-compat.patch` (`col2` → `[2]`,
  `GetRow0/1()` → `Row(0/1)`; szkic upstream `issue-16`).

Skrypty: `tools/native/build_nrd.sh`,
`tools/native/install_ai_runtime_libs.sh`. Wynik:
`.data/native/nrd/libNRD.so` (SHA-256
`3c7cccdf070a5705c19bdb34b436609dc5254344f4e8620d90f09fb83621c698`),
kopiowany obok runtime/HdRemix.

### 3.2. Ładowanie i integracja

`rtx_nrd_context.cpp` na Linuksie ładuje `libNRD.so` przez `dlopen` z:
`RTX_REMIX_NRD_LIBRARY`, katalogu modułu (`dladdr` + canonical), katalogu
wykonywalnego, cwd i domyślnej ścieżki loadera; brakujące entry pointy i
niezgodna wersja są jawnym błędem (NRD wyłączone, bez atrapy). Na Windows
pozostaje `LoadLibraryW("NRD.dll")`.

Zbadany przepływ danych w istniejącym kodzie NRD:

* wejścia: `diffuse_hitT`/`specular_hitT` (lub łączone), `normal_roughness`,
  `linearViewZ`, `motionVector`; wektor ruchu jest skalowany do 2.5D
  (`motionVectorScale`), przekazywane są macierze kamery bez jittera oraz
  `cameraJitter`,
* historia/akumulacja: `AccumulationMode::CLEAR_AND_RESTART` przy
  `resetHistory`, zmianie ustawień, cięciu kamery i zmianie trybu
  integracji/rate; w przeciwnym razie `CONTINUE`,
* tryby: NRD ReBLUR/RELAX wybierane przez `rtx.denoiserMode` /
  `rtx.useDenoiser`; `rtx.useDenoiserReferenceMode` akumuluje referencję;
  `denoiseDirectAndIndirectLightingSeparately` decyduje o rozdzieleniu
  sygnałów.

### 3.3. Weryfikacja i jakość

* Runtime loguje `[RTX] NRD loaded from .../libNRD.so`; testy offscreen
  default/NRD/DLSS SR/DLSS RR/raw dają cztery różne obrazy (SHA-256 różne).
* Metryki MAE/PSNR „względem `raw`” zostały usunięte (audyt, grudzień 2026):
  `raw` to zaszumiony obraz jednego próbkowania, a nie wzorzec jakości, więc
  odległość od niego nie mierzy jakości odszumiania (lepszy denoiser może mieć
  *większy* MAE). Do porównań jakości potrzebny jest wzorzec akumulowany
  (`rtx.useDenoiserReferenceMode`), co pozostaje do zrobienia.
* `rtx.resetDenoiserHistoryOnSettingsChange` i reset historii przy zmianach
  sceny są używane przez istniejący `RtxContext`; testy deterministyczne
  640×360×40 przechodzą (20/20).

## 4. Natywny NGX / DLSS

### 4.1. SDK i biblioteki

Wykorzystano oficjalny SDK DLSS z
`https://github.com/NVIDIA/DLSS` tag `v310.9.16` (statyczne
`libnvsdk_ngx.a` w `sources/dxvk-remix/submodules/dlss`) oraz oficjalne
biblioteki feature dla Linuksa (pobrane skryptem `fetch_ngx_libs.sh`,
SHA-256 zweryfikowane; pliki w `.data/native/ngx`, nie commitowane):

* `libnvidia-ngx-dlss.so.310.9.16` — `30982c937afed85c96b8d313323de9a650a2eec6de1bb0f714b21750f4ce98f6`,
* `libnvidia-ngx-dlssd.so.310.9.16` — `a5d59de18841f15779039dda567a15dd723ba737915f489271fdb5f109fbfb96`,
* `libnvidia-ngx-dlssg.so.310.9.16` — `574839cae01c835de4d5845c36ca9cf75361f8160bd52397142c36a24e29e6f7`,
* sterownikowy `libnvidia-ngx.so.1` (systemowy, NVIDIA 620.70.10).

`rtx_ngx_wrapper_linux.cpp` implementuje pełny `NGXContext` + konteksty DLSS
SR, Ray Reconstruction i DLFG (logika przeniesiona z
`rtx_ngx_wrapper.cpp` z poprawkami POSIX); wyszukiwanie bibliotek przez
`dladdr`/katalog modułu, katalog binarki, `RTX_REMIX_NGX_DIR` i cwd.

### 4.2. Stan funkcji (UI i runtime)

| Funkcja | Stan | Konkretna przyczyna / dowód |
| --- | --- | --- |
| DLSS Super Resolution | **Dostępna** | `libnvidia-ngx-dlss.so.310.9.16` + sterownik; test `DXVK_RAY_RECONSTRUCTION=0` loguje NGX initialized, obraz różny od RR/NRD/raw; benchmarki |
| DLSS Ray Reconstruction | **Dostępna** | `libnvidia-ngx-dlssd.so.310.9.16`; log `Ray Reconstruction feature init=1 input=1280x720 output=1920x1080`, dispatch aktywny; obraz różny |
| DLSS Frame Generation (FG/MFG) | **Częściowo** | biblioteka `libnvidia-ngx-dlssg` ładuje się i NGX raportuje `Frame Generation: available`, ale prezentacja generowanych klatek nie jest podłączona do ścieżki viewportu Hydra/offscreen na Linuksie; benchmark raportuje `frames_generated=0` i nie wlicza ich do FPS |
| DLSS Neural Rendering (DLSS-NR) | **Niedostępna** | publiczne SDK NGX dla Linuksa nie zawiera nagłówków `nvsdk_ngx_*dlssnr*` ani biblioteki feature; kod ma jawny komunikat `NVIDIA DLSS-NR not supported` (brak stubu udającego działanie) |
| NVIDIA Reflex / NvLowLatency | **Niedostępna** | `NvLowLatencyVk.dll` występuje tylko w paczce Windows; brak natywnej biblioteki Linux/ścieżki NVAPI; preferencja jest zapisywana dla zgodności z Windows |
| NRC | **Niedostępna** | `NRC_Vulkan.dll` tylko Windows; runtime loguje `[RTX Neural Radiance Cache] not supported on this platform (no native NVIDIA NRC library)`; używane są SHaRC/ReSTIR GI |
| RTX IO | **Niedostępna** | `rtxio.dll` tylko Windows; Linux używa asynchronicznego wczytywania zasobów przez CPU |
| Aftermath | **Niedostępna** | `GFSDK_Aftermath_Lib.x64.dll` tylko Windows; używane są logi/walidacja Vulkan |
| Intel XeSS | **Niedostępna** | `libxess.dll` tylko Windows; dostępne fallbacki TAA-U/NIS |
| TAA-U / NIS | **Dostępne** | wbudowane w DXVK-remix |

### 4.3. Weryfikacja trybów

Test offscreen 320×180×4 (obrazy i logi w `.data/tmp/stage6/tests/ngxcheck/`):

| Tryb | Środowisko | SHA-256 obrazu |
| --- | --- | --- |
| DLSS RR (domyślny) | — | `b577b53e…` |
| DLSS SR | `DXVK_RAY_RECONSTRUCTION=0` | `702dbc41…` |
| NRD | `RTX_DLSS_PRESET=0` | `6b45f26f…` |
| Raw | `RTX_DLSS_PRESET=0 DXVK_USE_DENOISER=0` | `b3100262…` |

W benchmarku NGX loguje inicjalizację w każdym trybie (również raw, bo
pierwsza klatka czeka na capabilities), ale tylko RR/SR dispatchują odpowiednie
feature; NRD jest ładowany z `libNRD.so`.

## 5. Natywne narzędzia tekstur

### 5.1. `rtx_texconv`

Zamiast `nvtt_export.exe` zbudowano natywny `rtx_texconv`
(`tools/native/rtx_texconv.cpp`), korzystający z legalnych źródeł:

* `bc7enc_rdo` (MIT/public domain, commit
  `b9438627eef73a1157e84201b6fa6eb2ffd6d9f0`) — BC7 (`bc7enc`) i BC4/BC5
  (`rgbcx`), dekoder BC7 `bc7decomp`,
* `stb_image` z istniejącego submodułu DLSS/NVIDIAImageScaling.

Funkcje: wejście PNG/TGA/BMP/JPG/DDS (BC4/BC5/BC7/RGBA8)/KMG; wyjście DDS DX10
`BC4_UNORM`/`BC5_UNORM`/`BC7_UNORM`/`R8G8B8A8_UNORM|SRGB` lub KMG100; pełny
łańcuch mipmap, filtry `box|triangle|kaiser|mitchell|min|max`, korekcja gamma
mipmap sRGB, `--normal` (renormalizacja BC5, bez sRGB), `--linear/--srgb`,
`--no-mips`. Podczas testów wykryto i naprawiono błąd, w którym
`source.sourceSrgb` nie był ustawiany z `--srgb`, więc korekcja gamma mipmap
była pomijana.

Wynik: `.data/native/textures/rtx_texconv` (SHA-256
`c22a45fd874b40a48632970c4408b041850afb7a88196f93b897585208676f4a`),
instalowany skryptem `install_texture_tools.sh` do `.data/native/{dxvk-core,hdremix}`
(nie do katalogu paczki Windows NVTT). Testy:
`tools/native/tests/texture_tools_test.py` — PASS (BC4/BC5/BC7/RGBA8/DDS/KMG,
mipmapy 8×8 i 6×4, sRGB/linear, gamma, normalne, DDS↔KMG, filtr min/max,
błąd `bc6h`).

### 5.2. Fallback w Toolkicie

`omni.flux.nvtt.core/library.py` na Linuksie szuka `rtx_texconv`
(`RTX_TEXCONV`, `PATH`, `.data/native/{textures,hdremix,dxvk-core}`,
przodkowie katalogu) i deleguje `encode_dds` dla BC4/BC5/BC7, weryfikując
nagłówek DXGI. `is_openexr`/`is_linear_image` sniffują nagłówki bez
FreeImage/NVTT.

Ograniczenia (jawne, bez atrapy):

* **BC6H_UF16** — `encode_dds` rzuca `RuntimeError("BC6H_UF16 is not supported
  by native rtx_texconv on Linux; use BC4, BC5 or BC7")`; brak otwartego
  enkodera BC6H w użytych źródłach.
* **OpenEXR / Radiance float helpers** (`convert_to_openexr`,
  `read_linear_image`, `write_openexr`) — wymagają NVTT/FreeImage C API
  (Windows); na Linuksie `_load()` zgłasza wyjaśniający
  `NvttUnavailableError` zamiast `os.add_dll_directory`/`FreeImage.dll`.
* **GPU** — `rtx_texconv` jest enkoderem CPU; oficjalny NVTT dla Linuksa i
  użyteczna paczka Compressonator CLI 4.6 wymagały niedostępnych bibliotek
  OpenEXR 2.5, więc nie były użyte. Ustawienie `use_cuda` nie zmienia ścieżki
  natywnej (brak GPU kompresora w tym etapie).

Test integracyjny Toolkita `tools/tests/texture_tools_test.py` — PASS
(BC4/BC5/BC7, nagłówki DDS, 4 mipmapy, sRGB/linear, jawne błędy BC6H/EXR).

## 6. WSI Wayland/X11 i demo okienkowe

* `dxvk_extensions.h`, `dxvk_instance.cpp`: opcjonalne
  `VK_KHR_xlib_surface` i `VK_KHR_wayland_surface` na Linuksie.
* `vulkan_presenter_linux.cpp` + `vulkan_window_linux.h`: natywny
  `VkSurfaceKHR` z `WindowHandle` (X11 `Display*`/`Window` lub Wayland
  `wl_display*`/`wl_surface*`), wybór formatu/present mode, `VkSwapchainKHR`,
  obrazy/widoki, semafory acquire/present, recreate po zmianie rozmiaru,
  obsługa `VK_ERROR_OUT_OF_DATE_KHR`/`VK_SUBOPTIMAL_KHR`, FPS limiter.
  Nagłówki X11/Wayland nie są wciągane do pozostałych jednostek kompilacji.
* `tools/native/linux_window.{h,cpp}`: Wayland `xdg-shell` (protokoły w
  `tools/native/wsi/`, kompilowane jako C) + X11 z `WM_DELETE_WINDOW`,
  `ConfigureNotify`, klawiatura (Esc zamyka, F11/Alt+Enter pełny ekran),
  pełny ekran Wayland/X11.
* `tools/native/remix_windowed_render.cpp`: renderuje tę samą scenę przez
  `RtxContext`, kopiuje do swapchain przez `DxvkSwapchainBlitter`, obsługuje
  `--screenshot`, `--fullscreen`, `--x11/--wayland`, resize i zamykanie.
* Na Waylandzie domyślny jest `MAILBOX` + pacing 60 Hz (obejście `issue-17`);
  X11 używa `FIFO`. `RTX_WSI_VSYNC=1/0` wymusza FIFO/MAILBOX.

Dowody (logi w `.data/tmp/stage6/tests/`):

* Wayland 640×360 5 klatek: `swapchain 640x360, format VK_FORMAT_B8G8R8A8_UNORM,
  presentMode VK_PRESENT_MODE_MAILBOX_KHR, images 3`, zrzut zapisany, czysty
  shutdown (`Natywny runtime RTX zamkniety`).
* Wayland fullscreen: okno `2991x1252 fullscreen=tak`, 3 klatki, zrzut
  zapisany, shutdown OK.
* X11/XWayland: start 640×360 FIFO, `xdotool windowsize 800x450` →
  `Resize: 800x450` + recreate swapchain, `Escape` zamyka okno, `APP_RC=0`,
  shutdown OK.
* Offscreen i HdRemix nie wymagają Presentera i pozostały bez zmian
  funkcjonalnych.

## 7. Integracja Toolkita

### 7.1. Ustawienia i panel AI

Dodano moduły `ai_settings.py` i `ai_settings_panel.py` w
`lightspeed.hdremix.renderer_settings`:

* sekcja **GPU & Feature Availability**: wykrywanie GPU (`nvidia-smi`, fallback
  `/proc/driver/nvidia/gpus/*/information`), sterownik, VRAM, statusy funkcji
  z konkretnymi przyczynami (NRD, DLSS SR/RR/FG/NR, Reflex, NRC, RTXIO,
  Aftermath, XeSS, GPU sharing, tekstury, WSI),
* ustawienia: Denoiser (NRD/Reference/Off), Upscaler (DLSS RR/SR/TAA-U/NIS/None),
  DLSS Quality, presety SR/RR, Frame Generation, liczba generowanych klatek,
  Reflex, Viewport Image Transfer (Auto/GPU/CPU).
* Wartości są zapisywane w `/persistent/exts/lightspeed.hdremix.renderer_settings/*`
  (domyślne w `config/extension.toml`), a `settings_bridge.py` subskrybuje
  zmiany, kolejkuje je do gotowości externu i wysyła przez
  `hdremix_set_configvar` (mapowanie m.in. na `rtx.useDenoiser`,
  `rtx.upscalerType`, `rtx.enableRayReconstruction`,
  `rtx.qualityDLSS`, `rtx.dlss.preset`, `rtx.rayreconstruction.preset`,
  `rtx.dlfg.*`, `rtx.reflexMode`, `rtx.hdremix.imageTransfer`).
* `rtx.hdremix.imageTransfer` / `imageTransferMode` (`auto|gpu|cpu`) jest
  obsługiwane w `Runtime::applySpecialConfigVariable`; nadal działa
  `RTX_HDREMIX_IMAGE_TRANSFER`, a tryb `cpu` wymusza awaryjny readback,
  `gpu` wymaga GPU image sharing. Domyślny transfer pozostaje `auto`.
* Panel preferencji jest wpięty w `preferences.py` (sekcja „AI Denoising &
  Upscaling”) i poprawnie czyszczony w `destroy()`.

### 7.2. Lokalizacja PL/EN

* Dodano wpisy do `tools/l10n/batches/09.json` (m.in. 106 tekstów UI
  Toolkita) i rozszerzono `extract_strings.py` o deskryptory
  `AiSetting`/`DlssSetting`/`FeatureStatus` oraz `add_frame` dla źródeł
  Toolkita (bez zwiększania szumu z frameworka).
* `tools/l10n/audit.py --language pl`: 1654/1685 (98,2%); **0 brakujących
  tekstów RTX Remix/Toolkit**; pozostałe 31 to opisy metadanych zewnętrznych
  rozszerzeń frameworka; 0 błędów placeholderów; `pl.json` zbudowany
  (`.data/tmp/stage6/l10n_audit.json`).
* `tools/tests/l10n_test.py` (PL) — `PROBE PASS`.

### 7.3. Test integracyjny Toolkita

`tools/tests/ai_settings_test.py` (headless, `--no-window`,
`RTX_REMIX_LANGUAGE=pl`) — PASS: zgodność domyślnych z
`extension.toml`, mapowania runtime dla wszystkich trybów, detekcja
`NVIDIA GeForce RTX 5090` / sterownik `620.70.10` / 32607 MiB, statusy
funkcji (NRD/DLSS SR/RR/tekstury/WSI/gpu_sharing Available, FG Partial,
DLSS-NR/Reflex/NRC/RTXIO/Aftermath/XeSS Unavailable z uzasadnieniem),
obecność tłumaczeń PL, budowa panelu omni.ui i push mostka do
`hdremix_set_configvar`.

## 8. Benchmarki 720p–4K

Skrypt: `tools/native/run_stage6_benchmarks.py` (offscreen runtime; 3
powtórzenia na kombinację, mediana w tabeli; surowe przebiegi i agregacja w
JSON/CSV). Pełna tabela: `docs/benchmarki-etap-vi.md` i
`docs/benchmarki-etap-vi.json`; obrazy i logi:
`.data/native/tests/stage6-benchmarks/{images,logs}` (16 obrazów PNG (4 tryby × 4 rozdzielczości, nadpisywanych przy
powtórzeniach), 16 kombinacji × 3 powtórzenia = 48 przebiegów).

Skrót (mediana FPS / średni czas klatki):

| Rozdzielczość | raw | NRD | DLSS SR | DLSS RR |
| --- | ---: | ---: | ---: | ---: |
| 720p | 204.58 fps / 4.888 ms | 386.53 / 2.587 | 298.75 / 3.347 | 267.51 / 3.738 |
| 1080p | 133.95 / 7.465 | 127.62 / 7.836 | 312.26 / 3.203 | 141.07 / 7.089 |
| 1440p | 68.17 / 14.670 | 66.66 / 15.002 | 145.88 / 6.855 | 154.52 / 6.472 |
| 4K | 40.76 / 24.535 | 37.61 / 26.591 | 102.55 / 9.751 | 94.50 / 10.582 |

Uwagi:

* Krótkie przebiegi offscreen (8–25 mierzonych klatek) są wrażliwe na
  chwilowe stany taktowania GPU/CPU; dlatego w JSON są wszystkie powtórzenia i
  percentyle (p50/p95/p99/max), a tabela to mediana z 3 powtórzeń. Względny
  trend (DLSS ~2–3× szybszy od raw/NRD przy 1440p–4K) jest powtarzalny.
* Zbierane są: FPS, mean/p50/p95/p99/max ms, czas ścienny, szczytowy RSS
  procesu, próbki `nvidia-smi` (średnia/maks. util., VRAM szczyt i Δ względem
  stanu sprzed startu, temperatura, średnia/maks. moc), dowody z logu
  (NGX initialized, NRD loaded, RR dispatch, clean shutdown).
* **FG**: `frames_generated=0` dla wszystkich przebiegów; nie utożsamiamy
  klatek generowanych z renderowanymi. Status FG i przyczyna są zapisane w
  `docs/benchmarki-etap-vi.{md,json}` oraz w UI (Partial).
* Wszystkie 4 tryby dają różne obrazy dla każdej rozdzielczości (4 różne
  SHA-256 na kombinację).

## 9. Regresja końcowa

Logi: `.data/tmp/stage6/tests/final/` oraz `.data/tmp/stage6/`.

| Test | Wynik |
| --- | --- |
| `run_posix_tests.sh` | 155/155, 0 błędów |
| `run_runtime_lifecycle_tests.sh` (100 cykli + active + concurrent) | OK, `fd_delta=0`, teardowny 101/101, 5/5, 2/2 |
| `run_offscreen_regression.sh` | 20/20 `d63b4df0…`, 3/3 exact=1 vs nowe referencje, walidacja 0 błędów |
| `run_hdremix_plugin_tests.sh` | 5 cykli, `queries OK`, `errors_clean=1`, OK |
| `tools/native/tests/texture_tools_test.py` | PASS |
| `tools/tests/ai_settings_test.py` | PASS |
| `tools/tests/texture_tools_test.py` | PASS |
| `tools/tests/l10n_test.py` (PL) | PASS |
| `tools/tests/hdremix_integration_test.py` (remix) | PASS (jeden przejściowy crash startowy Kitu w `omni.kit.renderer.init`/`libnvidia-glcore`, czysty rerun PASS) |
| `tools/tests/hdremix_scene_features_test.py` (remix) | PASS po kalibracji progu kontrastu półprzezroczystego pasa pod natywny NRD (cutout vs blend nadal różne, mean=0.878, changed=0.0036) |
| `tools/tests/rtx_scene_test.py` (storm / rtx / remix) | 3/3 rc=0: zrzuty 139 635 / 1 765 332 / 116 004 B |
| `tools/tests/comfyui_connect_test.py` | 6 workflow, `PROBE PASS` |
| `tools/tests/services_probe.py` | REST `/status` 200 `OK`, 40 ścieżek; MCP 35 narzędzi; PASS |
| `tools/tests/usdg_assets_test.py` | 3/3 SHA-256 zgodne |
| `tools/l10n/audit.py --language pl` | 1654/1685 (98,2%), 0 brakujących Toolkit, 0 błędów placeholderów |
| WSI demo Wayland/X11 | Wayland 5 klatek + fullscreen 2991×1252 + zrzuty; X11 resize 800×450 + Esc + clean shutdown |

Uwagi:

* Referencje offscreen zostały zaktualizowane, bo domyślny render ma teraz
  realny NRD/DLSS RR (w etapie V NGX był stubem i runtime spadał do TAA-U):
  nowe skróty referencyjne: main `d63b4df0…`, camera `c143b721…`, lighting
  `6c9cab1f…` (skopiowane do `.data/native/reference-stage3` i
  `rtx-remix/captures`, katalog ignorowany przez git).
* `hdremix_scene_features_test.py` miał dwa progi (15 dla zieleni i 1.0/0.01
  dla różnicy cutout/blend) skalibrowane pod ścieżkę bez NRD/DLSS z etapu V;
  przy natywnym NRD/RR zmierzono odpowiednio 10 i 0.878/0.0036. Progi
  zmieniono na 5 i 0.7/0.002 z komentarzem; test nadal wymaga widocznego
  zielonego pasa i różnicy obrazów cutout/blend (w trybie raw wartości są
  większe: 30 i 4.67/0.168).
* `hdremix_integration_test.py`: pierwszy przebieg zakończył się SIGSEGV w
  wątku `libnvidia-glcore` podczas startu Kitu (przed skryptem testowym, w
  `omni.kit.renderer.init`); kolejny pełny przebieg zakończył się `PROBE PASS`
  (wszystkie 11 sprawdzeń). Podobne przejściowe zdarzenia startowe/shutdown
  Kitu występowały już w etapie V; nie powtarzają się w testach lifecycle.

## 10. Pliki i skrypty

* `tools/native/`: `build_nrd.sh`, `fetch_ngx_libs.sh`,
  `install_ai_runtime_libs.sh`, `build_texture_tools.sh`,
  `fetch_texture_tools.sh`, `install_texture_tools.sh`, `rtx_texconv.cpp`,
  `build_windowed_render.sh`, `linux_window.{h,cpp}`,
  `remix_windowed_render.cpp`, `tools/native/wsi/xdg-shell-*`,
  `run_with_backtrace.{py,sh}`, `run_stage6_benchmarks.py`,
  `tests/texture_tools_test.py`, `patches/nrd-4.14.0-mathlib-compat.patch`.
* `tools/tests/`: `ai_settings_test.py`, `texture_tools_test.py`.
* `sources/dxvk-remix`: `rtx_ngx_wrapper_linux.cpp`, `rtx_ngx_wrapper.h`,
  `rtx_nrd_context.cpp`, `rtx_file_watch_linux.cpp`, `rtx_ray_reconstruction.cpp`,
  `vulkan_presenter_linux.cpp`, `vulkan_window_linux.h`, `vulkan_loader.h`,
  `dxvk_extensions.h`, `dxvk_instance.cpp`,
  `hdremix-linux/hdremixRuntime.{h,cpp}`.
* `sources/toolkit-remix`: nowe `ai_settings.py`, `ai_settings_panel.py`;
  zmiany `preferences.py`, `settings_bridge.py`, `config/extension.toml`,
  `omni.flux.nvtt.core/library.py`, katalogi l10n i `tools/l10n`.
* Dokumentacja: `docs/etap-vi.md`, `docs/benchmarki-etap-vi.{md,json}`,
  szkice `docs/upstream-contributions/issues/issue-14..18`.

## 11. Ograniczenia i szkice upstream

1. BC6H i OpenEXR w natywnym pipeline tekstur są niedostępne (jawny błąd
   w Toolkicie; opis w `issue-15`); asset pipeline używający HDR/EXR wymaga
   tych funkcji po stronie Windows lub przyszłego natywnego enkodera.
2. Kompresja tekstur jest CPU; GPU wymagałoby natywnej biblioteki kompresji
   (NVTT/Compressonator) zależnej od OpenEXR 2.5 lub innego enkodera GPU.
3. DLSS FG/MFG: NGX raportuje dostępność biblioteki, ale prezentacja
   generowanych klatek nie jest zintegrowana z HdRemix/Hydra; nie są one
   raportowane jako wyrenderowane. DLSS-NR, Reflex, NRC, RTXIO, Aftermath,
   XeSS są niedostępne z powodów opisanych w sekcji 4.2 i w UI.
4. NVIDIA 620.70.10 Wayland FIFO stall (`issue-17`) — obejście MAILBOX;
   NVIDIA NGX Linux eventfd leak przy powtarzanym Init/Shutdown w jednym
   procesie (`issue-18`) — obejście przez leniwą inicjalizację; oba zgłoszone
   jako lokalne szkice, nic nie opublikowano.
5. Upstream `rtx-remix` `NRDContext`/`NRD v4.14 + MathLib v11` — szkice
   `issue-14` i `issue-16`; zmiany Windows zachowują dotychczasowe API.
6. Ograniczenia Kit/X11/GLX teardownu surowych okien viewportu z etapu V
   pozostają poza delegatem (testy Headless viewportów); StageCraft i delegat
   HdRemix przechodzą testy.
