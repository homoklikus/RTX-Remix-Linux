# RTX Remix na Linuksie (natywny port)

*English version: [README.md](README.md)*

Nieoficjalny natywny port NVIDIA RTX Remix Toolkit i runtime'u RTX Remix na Linuksa. Oba działają
natywnie, bez Wine i Protona. Projekt zachowuje interfejs i funkcje Toolkitu i pozostaje zgodny
z projektami remasterów utworzonymi na Windowsie.

To repozytorium zawiera narzędzia, łatki portu i dokumentację. Nie zawiera kodu źródłowego ani
plików binarnych NVIDIA. `tools/bootstrap.sh` pobiera źródła upstream w przypiętych wersjach
i nakłada łatki.

> **Stan: prace trwają.** Port jest testowany na jednym komputerze: Debian 13, KDE Plasma na
> Waylandzie i X11, NVIDIA GeForce RTX 5090 ze sterownikiem 620.70.10. Innych konfiguracji nie
> sprawdzano.

## Co działa

- **RTX Remix Toolkit** na Kit SDK 110 dla Linuksa: start z interfejsem i bez niego, tworzenie
  projektów, import i eksport, REST API i MCP, integracja z ComfyUI, interfejs po angielsku
  i po polsku.
- **Natywny viewport HdRemix** (`HdRemix.so`): delegat renderujący Hydry dla otwartego runtime'u
  Remix. Obsługuje materiały MDL (AperturePBR, Translucent), skinning UsdSkel, cząsteczki,
  PointInstancer i AOV głębi.
  - **Pula urządzeń (domyślnie włączona od etapu 9):** jedno urządzenie Vulkan jest używane
    ponownie przy ponownym otwarciu projektu i przy przejściu do innego projektu. Ponowne otwarcie
    trwa 0,22 s zamiast 2,9 s, a wyciek sterownika NVIDIA przy niszczeniu urządzenia (zob. Znane
    problemy) przestaje się sumować. Wyłączenie: *Preferencje → HdRemix Renderer → Pula urządzeń* (po ponownym
    uruchomieniu), `--/exts/lightspeed.hydra.remix/devicePool=false` albo `RTX_HDREMIX_DEVICE_POOL=0`.
- **Częstotliwość odświeżania interfejsu (tylko Linux, etap 9):** główna pętla Toolkitu jest
  domyślnie ograniczona do 60 Hz. *Preferencje → HdRemix Renderer → Częstotliwość odświeżania
  interfejsu* pozwala wybrać 30 Hz, 60 Hz, 120 Hz albo „Bez ograniczenia”. Wersja dla Windows
  się nie zmienia. Pomiary każdego ustawienia są w `docs/etap-9.md`.
- **Natywny runtime** (dxvk-remix zbudowany dla Linuksa):
  - NRD;
  - DLSS Super Resolution, Ray Reconstruction i Frame Generation przez oficjalne biblioteki NGX
    dla Linuksa;
  - Reflex (`VK_NV_low_latency2`);
  - OpenXR, a także OpenVR przez `libopenvr_api.so` (SteamVR albo OpenComposite na runtime OpenXR;
    etap 9);
  - RTX IO z własną ścieżką GDeflate;
  - SHaRC;
  - **niezależna implementacja Neural Radiance Cache** z backendem FP32 i backendem Tensor Core.
- **Remix API na Linuksie:** `remixapi_Startup`, `Present` i `Shutdown` z natywnym oknem X11 lub
  Wayland (`remixapi_LinuxWindow`), prezentacja do innego okna przez `hwndOverride` oraz tryb bez
  swapchaina, w którym obraz zwraca `dxvk_GetExternalSwapchain`. Program może też zarejestrować
  własne urządzenie (`remixapi_dxvk_RegisterNativeDevice`). Funkcje związane wyłącznie z D3D9
  (`dxvk_CreateD3D9`, `dxvk_RegisterD3D9Device`, `dxvk_GetVkImage`, `dxvk_CopyRenderingOutput`
  z powierzchnią D3D9) nie mają sensu bez D3D9; natywne odpowiedniki opisuje `docs/etap-9.md`.
- **Natywne wtyczki USD:** `usdg`, `RemixCategories` i `RemixParticleSystem`.
- **Gry:** runtime dla Windows przechwytuje gry Direct3D 9 uruchomione przez Wine. Przechwycenia
  otwierają się w natywnym Toolkicie, gdzie są edytowane i pakowane jako mod. Sprawdzono
  RemixSample oraz dwie gry dostępne bezpłatnie: Unreal Tournament GOTY i Unreal Gold (łatki
  OldUnreal z rendererem Direct3D 9, `tools/game/`). Nie udało się wykazać, że mod zmienia obraz w tych dwóch grach
  (kamera w intro zależy od czasu), zob. `docs/etap-9.md`. Proton jeszcze nie działa, zob. Znane problemy.
- **Narzędzia testowe:**
  - testowy renderer offscreen i okienkowy;
  - pełny zestaw testów regresji;
  - statystyczna referencja obrazu dla NRD;
  - diagnostyka problemów sterownika.

Pełne porównanie funkcji z Windows: `docs/etap-9.md` (etap 9) i `docs/etap-7.md`, rozdział 7.

## Czego nie ma

- **DLSS-NR** (generatywne renderowanie neuronowe NVIDIA prowadzone przez geometrię 3D): zamknięty
  model bez SDK dla Linuksa. Niezależny prototyp badawczy opisuje
  `docs/neuronowe-ulepszanie-obrazu.md`; nie osiąga celu i nie jest częścią runtime'u.
- **Natywne przechwytywanie gier Windows** bez Wine: przechwycenie wymaga runtime'u dla Windows.

## Układ repozytorium

| Ścieżka | Zawartość |
|---|---|
| `tools/bootstrap.sh` | odtwarza cały projekt od zera: źródła, zależności, budowa, szybki test |
| `tools/port/sources.conf` | przypięte repozytoria upstream, commity bazowe i gałęzie portu |
| `patches/dxvk-remix/`, `patches/toolkit-remix/` | port jako serie łatek `git am` na przypiętych commitach upstream |
| `tools/native/` | skrypty budowy natywnego runtime'u, shaderów, HdRemix i wtyczek USD oraz testy natywne |
| `tools/tests/` | testy regresji Toolkitu i runtime'u (`run_full_regression.sh`) |
| `tools/game/` | uruchamianie gier Windows z runtime'em Remix przez Wine lub Protona; instalator gier OldUnreal |
| `tools/neural/` | badanie neuronowego ulepszania obrazu (etap 9) |
| `tools/diag/` | skrypty diagnostyczne i statystyczne oraz budowa pakietu zgłoszeń dla NVIDIA |
| `docs/` | raporty etapów, raport portu i audyty (głównie po polsku) |
| `docs/nvidia/` | projekty zgłoszeń dla NVIDIA (po angielsku), jedno na problem; niewysłane |
| `docs/upstream-contributions/` | nieopublikowane projekty zgłoszeń i łatek do RTX Remix upstream |

## Budowa

Wymagania:

- git, curl i python3;
- g++ 13 lub nowszy, cmake, ninja i meson;
- glslangValidator i patchelf;
- loader Vulkan i sterownik NVIDIA z obsługą ray tracingu;
- Wine, używane tylko podczas budowy do uruchomienia kompilatora shaderów NVIDIA. Obsługiwana jest
  też natywna budowa Slang, zob. `docs/etap-7.md`, rozdział 6.

```bash
tools/bootstrap.sh            # wszystkie etapy: źródła, zależności, budowa, test
tools/bootstrap.sh sources    # klonuje przypięte repozytoria upstream i nakłada łatki
tools/run-toolkit.sh          # uruchamia Toolkit
tools/tests/run_full_regression.sh
```

Wszystkie duże dane zostają w `./.data` w katalogu projektu: pakiety, wyniki budowy, pamięci
podręczne i wyniki testów. Bootstrap pobiera komponenty NVIDIA kanałami NVIDIA (packman, NGX).
Akceptacja ich licencji należy do użytkownika. To repozytorium żadnego z nich nie rozpowszechnia.

Dokumentacja użytkownika (po polsku i po angielsku): `docs/uzytkownik.md`.

## Znane problemy

- **Awaria sterownika NVIDIA (A1).** Sporadyczny SIGSEGV w wątku utworzonym przez sterownik
  (`libnvidia-glcore`) podczas startu urządzenia. Występuje w Toolkicie i w rendererach testowych.
  Ograniczenie równoległej kompilacji potoków w Toolkicie (`compileSafety`) zmniejsza częstość,
  ale nie usuwa awarii. Projekt zgłoszenia: `docs/nvidia/A1-driver-thread-crash-en.md`.
- **Wyciek sterownika NVIDIA przy niszczeniu urządzenia (A3).** `vkDestroyDevice` nie zwalnia
  potoków ray tracingu, ok. 20 MB na zniszczone urządzenie. Z włączoną pulą ponowne otwarcie
  projektu nie niszczy już urządzenia. Projekt zgłoszenia: `docs/nvidia/A3-device-destroy-leak-en.md`.
- **Pamięć sterownika NVIDIA na każde wysłanie do kolejki (A7).** Ok. 19 bajtów pamięci hosta na
  każde `vkQueueSubmit` zostaje zajęte aż do zniszczenia urządzenia. Przyrost pamięci Toolkitu
  idzie za częstością wysyłania; limit interfejsu 60 Hz go zmniejsza (etap 8: sterta 280 MB/h bez
  limitu, 107 MB/h przy 60 Hz). Projekt
  zgłoszenia: `docs/nvidia/A7-submit-memory-en.md`.
- **Proton.** W GE-Protonie most Remix startuje, a serwer tworzy urządzenie, ale żadna klatka nie
  dociera do okna gry (szczegóły w `docs/etap-9.md`). Do przechwytywania należy używać Wine.
- **Błąd kompozytora nieba w upstream, poprawiony w porcie.** Kompozytor nieba w upstream
  zostawiał niezainicjalizowany stan stencila, przez co pamięć podręczna stanów DXVK rosła bez
  końca. Istniejące pliki `*.dxvk-cache` zachowują nieaktualne wpisy i można je usunąć.

## Licencja

Narzędzia, skrypty i dokumentacja w tym repozytorium są udostępnione na licencji MIT, zob.
`LICENSE`.

Łatki w `patches/` zmieniają kod innych projektów i są rozpowszechniane na licencji projektu,
którego dotyczą:

- `patches/dxvk-remix/`: dxvk-remix, licencja w stylu zlib/libpng (DXVK) i MIT (NVIDIA);
- `patches/toolkit-remix/`: toolkit-remix, Apache License 2.0.

Teksty licencji upstream są częścią tych repozytoriów, które klonuje `tools/bootstrap.sh`.
Opcjonalne narzędzia innych autorów pobierane przez testy do `.data` (Monado, OpenXR SDK,
OpenComposite, `libopenvr_api.so` Valve, łatki OldUnreal) zachowują własne licencje i nie są
rozpowszechniane.

## Zastrzeżenie

To niezależny projekt społeczności. Nie jest powiązany z NVIDIA ani przez nią popierany.
NVIDIA, RTX, RTX Remix, DLSS i Omniverse są znakami towarowymi NVIDIA Corporation. Projekt nie
obchodzi żadnych zabezpieczeń licencyjnych. Zamknięte komponenty NVIDIA są używane wyłącznie
przez ich oficjalne dystrybucje dla Linuksa.
