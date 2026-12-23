# RTX Remix Toolkit — natywny port na Linuksa

Raport z prac prowadzonych w katalogu projektu. Dokument opisuje wyłącznie wyniki
faktycznie uzyskane na tej maszynie; pozycje niezweryfikowane są wyraźnie oznaczone.

## 1. Cel

Uruchomienie oficjalnego NVIDIA RTX Remix Toolkit natywnie na Linuksie, bez Wine i
Protona, z zachowaniem interfejsu, funkcjonalności i kompatybilności projektów
remasterów tworzonych po stronie Windows. Instalacja Windows (przez Wine) służy
wyłącznie jako referencja do porównania zawartości i zachowania.

## 2. Środowisko

| Element | Wartość |
| --- | --- |
| Dystrybucja | Debian 13 (testing) |
| Pulpit | KDE Plasma, Wayland (`WAYLAND_DISPLAY=wayland-0`, `DISPLAY=:1`) |
| GPU | NVIDIA GeForce RTX 5090 (sterownik 620.70.10) + iGPU AMD Radeon (RADV) |
| Python | 3.12.13 z pakietu Kit (`manylinux_2_35_x86_64`) |

System zawiera także iGPU AMD, które Kit wykrywa jako pierwsze. Skrypt
`tools/env.sh` wymusza kartę NVIDIA przez `VK_ICD_FILENAMES`,
`__NV_PRIME_RENDER_OFFLOAD=1` i `__NV_VK_LAYER_NV_optimus`.

Wszystkie dane projektu (pakiety packman, instalacja referencyjna Windows,
wynik budowy) leżą w katalogu projektu, w `./.data` — nic nie jest zapisywane
poza nim. Ścieżka projektu zawiera spacje, co było źródłem wielu błędów
narzędzi (patrz sekcja 6).

## 3. Referencja Windows (Wine)

1. Pobrano thin installer 1.6.1 (6,8 MB) i rozpakowano archiwum 7z SFX.
2. Z `RTXRemix/RTXRemix.nvi` odczytano adres pełnego pakietu:
   `https://d1oqksizpb0e3d.cloudfront.net/RTXRemixInstaller@1.6.1.0.exe`
   (2 979 335 352 bajtów).
3. Pełny instalator rozpakowano narzędziem `7z` do `.data/win-install/`
   (8,9 GB, 39 709 plików): `kit/`, `exts/` (197 rozszerzeń), `extscache/`
   (165 pakietów), `deps/remix_runtime`, `apps/*.kit`.
4. Próba instalacji przez Wine 10.0 (`setup.exe -s -noreboot -noeula`,
   `WINEPREFIX=.data/wine/rtxremix`) **nie powiodła się**: instalator NVIDIA
   wymaga weryfikacji podpisu Authenticode, której Wine nie realizuje, i kończy
   pracę błędem `0xe0e000a9 … is not digitally signed`, po czym zapętla
   pobieranie. Proces przerwano.

Wniosek: instalator Windows nie jest użyteczny na Linuksie nawet przez Wine.
Sam pakiet aplikacji pozyskano jednak przez rozpakowanie SFX i wykorzystano go
jako referencję układu plików i wersji rozszerzeń.

Z referencji odczytano m.in. wersję Kit SDK używaną przez wydanie 1.6.1:

```
Kit SDK Version: 110.1.1+production.305458.6312fa25.gl
```

## 4. Źródła i wersje

Repozytoria sklonowane do `sources/`: `toolkit-remix`, `rtx-remix`, `dxvk-remix`,
`bridge-remix`, `ComfyUI-RTX-Remix`, `Linux-RTX-Remix`, `rhYgtaSA`,
`kit-app-template`, `omniverse-kit`.

Budowany jest Toolkit z gałęzi `main` (wersja `1.7.0-dev`), zgodnie z
`deps/kit-sdk.packman.xml`, który wskazuje `kit-kernel@110.1.1`. Pakiet kernela
dla Linuksa to
`kit-kernel@110.1.1+production.manylinux_2_35_x86_64.release` z publicznego
serwera `d4i3qtqj3r0z5.cloudfront.net` (wariant `linux-x86_64` nie istnieje,
klucz NGC nie jest potrzebny).

## 5. Budowa natywna

```
source tools/env.sh
cd sources/toolkit-remix
./repo.sh build
```

Wynik: `BUILD (RELEASE) SUCCEEDED`, katalog
`_build/linux-x86_64/release/` zawiera `kit`, `exts`, `apps`, `extscache`
(167 rozszerzeń) oraz skrypty uruchomieniowe. Log: `logs/repo-build-*.log`.

## 6. Poprawki przenośności

Wszystkie zmiany są minimalne i dotyczą rzeczywistych błędów; nie zawierają
obejść zabezpieczeń licencyjnych ani atrap.

### 6.1. Ścieżki ze spacjami w skryptach powłoki

W ok. 23 plikach `.sh` (`repo.sh`, `build.sh`, `format_code.sh`,
`lint_code.sh`, `source/shell/*.sh`, `source/extensions/*/bin/*.sh`,
`source/templates/*.sh`) zamieniono

```bash
SCRIPT_DIR=$(dirname ${BASH_SOURCE})
```

na

```bash
SCRIPT_DIR=$(dirname "${BASH_SOURCE[0]}")
```

Bez cudzysłowów katalog projektu `…/RTX Remix linux/…` rozjeżdżał się na dwa
argumenty i skrypty nie startowały.

### 6.2. Generator skrótów CLI (`repo.toml`)

W `[repo_build] pre_build.commands` argument `--exec` przekazywał niecytowaną
ścieżkę `tools/custom/generate_app.py`. Kit dzieli ten argument po spacjach i
zgłasza `Can't find a file to execute: /…/RTX`. Ścieżkę ujęto w cudzysłowy:

```toml
"--exec", "\"${root}/tools/custom/generate_app.py\" -id … -n …"
```

Kit parsuje `--exec` jak powłoka, więc cudzysłowy w wartości są respektowane.

### 6.3. `lightspeed.trex.schemas` — katalog pluginów USD

`plugin.py` wyliczał katalog pluginów USD przez
`os.path.dirname(__file__) + "../../../usd/plugins"`. W zbudowanym rozszerzeniu
katalog `lightspeed` jest dowiązaniem do drzewa źródeł, a jądro systemu
rozwiązuje `..` po dowiązaniu, więc ścieżka wychodziła poza katalog rozszerzenia
i nie zawierała pluginów USD. Skutkiem był `FileNotFoundError` i kaskadowa
awaria 23 rozszerzeń (`No module named 'lightspeed.trex.schemas'`).

Poprawka: katalog liczony przez API Kitu, które zwraca ścieżkę zbudowanego
rozszerzenia:

```python
ext_manager = omni.kit.app.get_app().get_extension_manager()
ext_path = ext_manager.get_extension_path_by_module(__name__)
plugins_root = os.path.join(ext_path, "usd", "plugins")
```

### 6.4. `lightspeed.aftermath.preload` — `ctypes.WinDLL` na Linuksie

`preload_aftermath()` wołał `ctypes.WinDLL`, które istnieje tylko na Windows.
Plik DLL Aftermath jest w pakiecie HdRemix, więc warunek „plik istnieje” był
spełniony i rozszerzenie padało z `AttributeError`.

Poprawka: stała `AFTERMATH_PRELOAD_SUPPORTED = os.name == "nt"` i wczesny
wynik `unsupported-platform`; ładowanie biblioteki przeniesiono do funkcji
`_load_aftermath_library()`. Konfiguracja `DXVK_CONFIG_FILE` działa dalej na
Linuksie, bo dotyczy DXVK, a nie Aftermath. Testy jednostkowe uzupełniono o
przypadek `unsupported-platform` i uniezależniono od platformy.

### 6.5. Zduplikowane moduły w prebundle'ach pip

Pakiety prebundle zawierają jednocześnie `moduł.py` i
`moduł.cpython-312-x86_64-linux-gnu.so`. Wbudowany w Kit „fast importer”
preferuje `.py`, podczas gdy Python preferuje moduł kompilowany. Gdy pakiet
(`charset_normalizer`) miesza obie implementacje, import kończy się błędem
`size changed, may indicate binary incompatibility`, a 4 rozszerzenia
(`lightspeed.trex.mcp.core`, `lightspeed.trex.comfyui.core`,
`lightspeed.trex.comfyui.widget`, `lightspeed.trex.stage_manager.plugin.widget.usd`)
nie startują.

Dodano skrypt `tools/custom/strip_shadowed_pip_fallbacks.py`, uruchamiany w
kroku pre-build tylko dla Linuksa (`pre_build."platform:linux-x86_64".commands`).
Usuwa on z prebundle'y te pliki `.py`, które są przesłaniane przez moduł
kompilowany o tej samej nazwie, oraz odpowiadające im `.pyc`.

Dodatkowo usunięto niekompletną kopię `charset_normalizer` 3.3.2 z
`extscache/omni.kit.pip_archive-*/pip_prebundle` (brak modułu `cd` dla cp312 —
pakiet tej wersji był nieużywalny); używana jest kompletna kopia 3.5.3 z
prebundle flux.

Po tych zmianach aplikacja startuje z włączonym fast importerem (ustawienie
domyślne) bez błędów.

### 6.6. Generatory skrótów CLI a `${…}` w szablonach

`tools/custom/generate_app.py` i `generate_mass_cli.py` podstawiały wartości
przez `str.format_map`, które traktuje `${BASH_SOURCE[0]}` jak pole formatu i
zamieniało je na `${`. W szablonach zostawało `SCRIPT_DIR=$(dirname "${")`, więc
wygenerowane skróty nie działały. Oba skrypty zamieniają teraz wyłącznie własne
placeholdery (`{extension_path}`, `{omni_flux_validator_mass_core}`,
`{experience}`) przez `str.replace`.

Dodatkowo `--exec` dla `generate_mass_cli.py` w `repo.toml` nie był cytowany;
Kit dzielił ścieżkę ze spacjami i zgłaszał `Can't find a file to execute`.

### 6.7. `SCRIPT_DIR` w skryptach generowanych przez Kit SDK

Skrypty startowe aplikacji (`.sh`) powstają z
`kit/dev/premade5-public.lua` i zawierały `SCRIPT_DIR=$(dirname ${BASH_SOURCE})`.
Przy ścieżce projektu ze spacjami `BASH_SOURCE` jest rozwiązywany do ścieżki
bezwzględnej, więc `dirname` dostawał dwa argumenty i skrypt kończył się
`Nie ma takiego pliku` na obciętej ścieżce. W lokalnej kopii Kit SDK (wersja
przypięta do 110.1.1) ujęto zmienną w cudzysłowy:

```bash
SCRIPT_DIR=$(dirname "${BASH_SOURCE[0]}")
```

Uwaga: to poprawka w pliku pakietu Kit SDK w `.data/packman`, więc po
ponownym pobraniu pakietu trzeba ją powtórzyć (albo uruchamiać
`tools/run-toolkit.sh`, który i tak korzysta z poprawionych skryptów).

## 7. Uruchomienie headless

```
source tools/env.sh
cd sources/toolkit-remix
./_build/linux-x86_64/release/lightspeed.app.trex.sh --no-window --/app/quitAfter=1
```

Wynik (logi `logs/run-trex-headless-5…8.log`):

* 318 rozszerzeń wystartowało,
* zero wpisów `[Error]`,
* `app ready`, kod wyjścia 0,
* powtarzalne w kolejnych uruchomieniach.

Sprawdzenie funkcjonalne schematu cząsteczek (`ParticleSystemAPI`) w działającej
aplikacji: `prim.ApplyAPI("ParticleSystemAPI")` zwraca obiekt, `HasAPI`
potwierdza zastosowanie, a atrybuty `primvars:particle:*` są poprawne.
Oznacza to, że schemat codeless USD działa mimo braku linuksowej biblioteki
`RemixParticleSystem.dll` (schemat jest opisany w `generatedSchema.usda`).

## 8. Wybór backendu renderującego

Brak natywnej biblioteki HdRemix nie blokuje pracy interfejsu. Dodano warstwę
wyboru backendu w `lightspeed.hydra.remix.core` (`backend.py`):

| Backend | Wartość | Silnik Hydry | Delegat | Uwagi |
| --- | --- | --- | --- | --- |
| HdRemix | `remix` | `pxr` | `HdRemixRendererPlugin` | domyślny na Windows, wymaga `HdRemix.dll` |
| Pixar Storm | `storm` | `pxr` | `HdStormRendererPlugin` | natywny, dostępny od razu (`omni.hydra.pxr`) |
| Omniverse RTX | `rtx` | `rtx` | — | wymaga rozszerzenia `omni.hydra.rtx`; jeśli go brak, wybierany jest Storm |
| Automatyczny | `auto` | — | — | Windows → `remix`, inne platformy → `storm` |

Wybór odbywa się ustawieniem `/app/renderer/backend` albo zmienną środowiskową
`RTX_REMIX_RENDER_BACKEND`. Profil backendu ustawia `/renderer/enabled`,
`/renderer/active`, `/pxr/rendermode`, `/pxr/renderers` oraz wyłącza aktywację
HdRemix w viewportach, gdy backend go nie używa. Kod HdRemix pozostał nietknięty:
przy backendzie `remix` nadal wczytuje DLL, rejestruje ścieżki i sprawdza
wsparcie. Testy: `tests/unit/test_backend.py` oraz istniejące testy
`lightspeed.trex.viewports.shared.widget` (63, wszystkie zielone).

Uwaga: trzy testy `test_preload_hdremix_dll_*` w
`lightspeed.hydra.remix.core` są testami Windows (podmieniają
`os.add_dll_directory`) i na Linuksie nie przechodzą niezależnie od tych zmian;
repozytorium i tak nie uruchamia testów `lightspeed.*` na Linuksie.

### 8.1. Omniverse RTX (`omni.hydra.rtx`)

Sprawdzono dostępność: rozszerzenia `omni.hydra.rtx` i `omni.hydra.usdrt_delegate`
nie są częścią tego builda (ani instalacji Windows RTX Remix). Próba pobrania z
rejestru Kitu nie powiodła się — rejestr jest w tej konfiguracji wyłączony
(`get_registry_extensions()` zwraca 0 pozycji, a adres blob storage nie udostępnia
listy pakietów bez protokołu rejestru). Backend `rtx` jest zaimplementowany i
gotowy: po dodaniu zależności `"omni.hydra.rtx" = {}` do aplikacji i przebudowie
wystarczy ustawić `/app/renderer/backend=rtx`. Dopóki rozszerzenia nie ma,
`resolve_backend()` bezpiecznie wybiera Storm.

### 8.2. Pixar Storm

`hdStorm.so` jest dostarczany w `omni.usd.libs`, więc Storm działa bez pobierania
czegokolwiek. Uruchomienie:

```bash
tools/run-toolkit.sh --/app/renderer/backend=storm
```

Zrzuty viewportu (Storm) potwierdzają renderowanie: scena proceduralna, projekt
`MainProject`, model FBX zaimportowany w czasie działania.

## 9. Testy funkcjonalne

Skrypty testowe leżą w `tools/tests/` (uruchamiane przez `--exec`):

| Test | Skrypt | Wynik |
| --- | --- | --- |
| Start GUI (okno) | `gui-default-1.log`, zrzut `gui-default.png` | ekran startowy z listą projektów |
| Render sceny proceduralnej | `viewport_capture.py` | PNG 138 KB, sześcian + sfera |
| Render projektu USD | `open_project_capture.py` | PNG 83 KB, projekt `MainProject` |
| Zaznaczanie primów | `functional_test.py` | `set_selected_prim_paths` → potwierdzone 2 ścieżki |
| Manipulatory | `functional_test.py` | `omni.kit.viewport.manipulator.transform-107.0.4` aktywny |
| Import modelu (FBX→USD) | `functional_test.py` | `ImporterCore.import_batch_async` → 70 KB USD |
| Tekstura | `functional_test.py` | `UsdUVTexture.inputs:file` ustawione na PNG |
| Zapis projektu | `functional_test.py` | `GetRootLayer().Export()` → plik zapisany |
| Eksport płaski | `functional_test.py` | `stage.Export()` → 365 KB, ponowne otwarcie OK |
| Zrzut viewportu po imporcie | `functional_test.py` | PNG 115 KB, widoczny model |

Log: `logs/run-functional-1.log`.

## 10. REST API i MCP

Aplikacja wystawia oba serwisy równocześnie:

* REST (Kit services): `http://127.0.0.1:8011` — `openapi.json` zwraca 40 tras,
  m.in. `/status`, `/stagecraft/project/`, `/stagecraft/layers/`;
  `GET /status` → `200 "OK"`, `GET /stagecraft/project/` →
  `{"detail": "No project is currently loaded."}` (poprawnie, bez projektu).
* MCP: `http://127.0.0.1:18014/mcp/` — protokół streamable HTTP; `initialize`
  zwraca `RTX Remix MCP Server` 4.0.10, `tools/list` zwraca **35 narzędzi**
  (`remix_open_project`, `remix_get_layers`, `remix_create_layer`,
  `remix_save_layer`, `remix_get_loaded_project` itd.).
  Wywołanie `remix_get_loaded_project` bez projektu zwraca czytelny błąd 404 z REST,
  co potwierdza, że MCP jest cienką warstwą nad tym samym API.

## 11. Analiza HdRemix.dll i możliwość `HdRemix.so`

Fakty z pliku `HdRemix.dll` (604 784 B, PE32+ x64):

* Eksportuje punkty wejścia wtyczki Carb (`carbOnPluginRegister`,
  `carbOnPluginStartup`, `carbGetPluginDeps`, …) oraz wąskie API Remix:
  `hdremix_issupported`, `hdremix_issupported_ex`, `hdremix_setconfigvariable`,
  `hdremix_getdlssneuralrenderingstatus`, `findworldposition_request`,
  `objectpicking_request`, `objectpicking_highlight`,
  `objectpicking_setcallback_*`.
* Linkuje `usd_hd`, `usd_hdSt`, `usd_hf`, `usd_hgi`, `usd_hgiGL` i `OPENGL32`
  (Biblioteki Hydry Kitu, namespace `pxrInternal_v0_25_11`), czyli jest delegatem
  Hydry prezentującym wynik przez HgiGL.
* Dynamicznie ładuje `d3d9.dll` i wywołuje `remixapi_InitializeLibrary` oraz
  `D3D9InterfaceEx::CreateDeviceEx` — to interfejs **Remix Runtime** (dxvk-remix).
  Renderer jest więc w `d3d9.dll`, a `HdRemix.dll` tylko tłumaczy scenę USD na
  wywołania RemixAPI i kopiuje obraz Vulkan→GL
  (`HgiGLCopyFromVulkanCmds`, `GL_NV_draw_vulkan_image`).

Wniosek: `HdRemix.so` nie wymaga odwzorowania D3D9 — wystarczy ta sama warstwa
tłumacząca, o ile istnieje natywny runtime Remix eksportujący `remixapi_*`.
Publiczny Remix SDK (`sources/dxvk-remix/public/include/remixapi`,
`documentation/RemixSDK.md`) definiuje ten interfejs w czystym C. Realny zakres
prac:

1. Zbudować natywny runtime Remix z `dxvk-remix` (renderer `src/rtx` + Vulkan
   WSI bez Win32; D3D9 jest zbędne dla Toolkit-a).
2. Zaimplementować `HdRemix.so` jako delegat Hydry (`HdRemixRendererPlugin`) z
   interopem obrazu (Vulkan→GL przez `HgiGLCopyFromVulkanCmds` albo bezpośrednio
   `HdSt` Vulkan), reużywając logiki z `HdRemix.dll` dla mapowania USD→RemixAPI.
3. Zachować API `hdremix_*` i `objectpicking_*` dla `lightspeed.hydra.remix.core`.

To duże zadanie (runtime Remix to dziesiątki tysięcy linii), ale jedyne miejsca
zależne od Windows to loader DLL, WSI i DLSS/NGX — reszta renderera jest
przenośna. Do tego czasu Storm daje pełny podgląd scen.

## 12. Poprawki pakietów Packman (idempotentne)

`tools/patches/apply_packman_patches.py` opisuje każdą poprawkę jako parę
„tekst zastany → tekst docelowy” i przy każdym uruchomieniu:

* nanosi poprawkę, jeśli tekst zastany jeszcze jest (robi kopię `.orig`),
* pomija plik, jeśli poprawka już jest,
* zgłasza ostrzeżenie, jeśli nie ma ani jednego, ani drugiego (zmiana upstream).

Zakres: `kit-kernel/*/dev/premake5-public.lua`, `repo_kit_tools/*/kit-template/...`
(`premake5-kit.lua`, `pull_kit_sdk.sh`, `pull_app.sh`) — cytowanie `SCRIPT_DIR`
i `bash "…/repo.sh" build_number`.

Skrypt jest wywoływany automatycznie przez `tools/run-toolkit.sh` oraz
`tools/build.sh`, więc poprawki wracają po każdym ponownym pobraniu pakietów.
Sprawdzenie: `tools/patches/apply_packman_patches.py --check --strict`.

## 13. Znane blokady i ograniczenia

> Stan z etapu I. Punkty 1 i 2 zostały rozwiązane natywnymi bibliotekami (`HdRemix.so`, `usdg.so`,
> `RemixCategories.so`). Aktualna lista funkcji niedostępnych na Linuksie i ograniczeń (projekt /
> sterownik / komponenty zamknięte): `docs/etap-8.md` §6.

1. **HdRemix (renderer viewportu 3D)** — pakiet `rtx-remix-hdremix` zawiera
   wyłącznie biblioteki Windows (`HdRemix.dll`, `d3d9*.dll`, DLSS). Obejście:
   backend `storm` (działa) lub `rtx` po dodaniu `omni.hydra.rtx`. Port
   `HdRemix.so` opisany w sekcji 11.
2. **`usdg` (format plików `.usdg`) i `RemixCategories`** — analogicznie tylko
   biblioteki Windows w pakiecie HdRemix. Schematy codeless działają; pliki
   `.usdg` wymagają natywnego pluginu.
3. **Wine + instalator** — niemożliwe z powodu weryfikacji podpisu (sekcja 3).
4. **Rejestr rozszerzeń Kitu** — wyłączony w tej konfiguracji, więc
   `omni.hydra.rtx` nie da się dociągnąć bez zmiany konfiguracji aplikacji.

## 14. Stan funkcjonalności

| Obszar | Stan |
| --- | --- |
| Kit SDK 110.1.1 dla Linuksa | działa |
| Budowa `tools/build.sh` | sukces, 0 błędów |
| Start aplikacji headless | `app ready`, 0 błędów |
| Pełne GUI (okno) | działa, ekran startowy i lista projektów |
| Viewport 3D (Storm) | działa, render scen i modeli |
| Viewport HdRemix | **działa** natywnie (`HdRemix.so`, etapy III–VIII); rzadkie awarie sterownika przy starcie (A1), ograniczane trybem `compileSafety`, nieusunięte (2 w pełnej regresji etapu 8), zob. `docs/etap-7.md` §1 i `docs/etap-8.md` §4; opcjonalna pula urządzeń (`RTX_HDREMIX_DEVICE_POOL=1`) |
| Pamięć długiej sesji Toolkitu | rośnie ok. 280 MB/h w trybie bez okna: błąd sterownika 620.70.10 (pamięć hosta na każde `vkQueueSubmit`, A7), nie Kit ani port; zob. `docs/etap-8.md` §3 |
| Schematy USD (`ParticleSystemAPI`) | działają |
| Zaznaczanie i manipulatory | działają |
| Import modeli (FBX→USD) | działa |
| Tekstury | materiał z `UsdUVTexture` tworzony |
| Zapis/eksport projektu | działa |
| REST API (`:8011`) | działa, 40 tras |
| MCP (`:18014`) | działa, 35 narzędzi |
| Poprawki Packman | automatyczne i idempotentne |
| Integracja ComfyUI | **działa**: PBRify w pełnym cyklu remasterowania (`tools/tests/run_remaster_cycle.sh`) |
| Lokalizacja interfejsu (EN/PL) | działa: 100 % katalogu (1693/1693), patrz `docs/lokalizacja.md` |
| Polskie znaki diakrytyczne | działają (dołączone czcionki + mapowanie glifów) |
| REST API / MCP w trybie PL | działa (`/status`, 35 narzędzi MCP) |
| Renderer Omniverse RTX | **działa** (path tracing, PBR, cienie) — patrz `docs/etap-ii.md` |
| Wybór renderera w GUI | menu „Mechanizm renderowania”, zapis wyboru, restart |
| ComfyUI | połączenie, workflow i generowanie PBR działają (etap 8) |
| Pełny cykl remasterowania | **działa** dla RemixSample: przechwycenie gry Windows pod Wine → projekt → edycje → PBR z ComfyUI → zapis/odczyt → mod z RTX IO → gra z modem pod Wine (etap 8 §5); dla UT i Unreal Gold zob. niżej |
| Cache potoków | wersjonowany (identyfikator runtime, stary plik → `.prev`), limit wariantów, czyszczenie z ustawień (etap 8 §1) |
| Eksport widocznego zbioru, MessageChannel, RemixAPI (kopia obrazu) | **działają** na Linuksie (gniazda abstrakcyjne zamiast okien Windows), etap 8 §2 |
| DLSS-NR | brak: zamknięty model bez SDK dla Linuksa; niezależny prototyp badawczy nie osiąga celu (`docs/neuronowe-ulepszanie-obrazu.md`) |
| OpenVR (natywnie) | **działa** przez `libopenvr_api.so` (SteamVR albo OpenComposite); negocjacja rozszerzeń sprawdzona z OpenComposite na Monado z symulowanym HMD (etap 9 §3) |
| `remixapi_Startup` z oknem natywnym | **działa** (X11/Wayland, `remixapi_LinuxWindow`, `hwndOverride`, tryb bez swapchaina), etap 9 §3 |
| Limit pętli głównej Toolkitu | 60 Hz domyślnie na Linuksie, preferencja 30/60/120/bez limitu (etap 9 §1) |
| Pula urządzeń HdRemix | włączona domyślnie, preferencja; ponowne otwarcie 0,22 s zamiast 2,9 s (etap 9 §2) |
| Gry UT GOTY i Unreal Gold pod Wine | przechwycenie → Toolkit → mod działa; wpływu moda na obraz w grze nie udało się wykazać (klatki niedeterministyczne), etap 9 §3 |
| Proton | **nie działa** (GE-Proton 10/11: klatka nie dociera do okna), etap 9 §3 |
| Natywny RemixCategories | **działa** (`RemixCategories.so`, TfType zarejestrowany) |
| Natywny USDG | **działa** (`usdg.so`, format `usdg` + resolver; własny pakiet 83,9 MB, odczyt i SHA-256 zweryfikowane) |
| Natywny rdzeń dxvk-remix | **191 modułów kompiluje się natywnie, 0 błędów**; shadery RTX z oryginalnego Slang NVIDIA (przez Wine, domyślnie); natywny publiczny Slang jako alternatywa, `docs/etap-7.md` §6 |
| Natywna inicjalizacja Vulkan | **działa** — RTX 5090, `VkDevice` + kolejka, `dlopen(RTLD_NOW)` OK |
| Natywny renderer RTX / HdRemix.so | **działa** — runtime, NRD, DLSS SR/RR/FG, niezależny NRC (FP32 i rdzenie Tensor); pełne porównanie z Windows: `docs/etap-7.md` §7 |

## 15. Odtworzenie środowiska

```bash
# 1. Budowa (nakłada poprawki Packman i uruchamia repo.sh build)
tools/build.sh

# 2. Uruchomienie: headless albo GUI
tools/run-toolkit.sh --headless
tools/run-toolkit.sh

# 3. GUI z natywnym backendem Storm
tools/run-toolkit.sh --/app/renderer/backend=storm

# 4. Testy funkcjonalne (zrzuty w .data/tmp)
RTX_PROJECT_PATH=<projekt.usda> RTX_TEST_DIR=$PWD/.data/tmp/functional \
    tools/run-toolkit.sh --headless --/app/renderer/backend=storm \
    --exec "\"$PWD/tools/tests/functional_test.py\""
```

Wszystkie ścieżki są wyliczane względem położenia plików; `tools/env.sh` nie
zawiera ścieżek bezwzględnych zapisanych na sztywno, a dane trzymane są w
`<projekt>/.data` (można wskazać inny katalog przez `RTX_REMIX_DATA_DIR`).
