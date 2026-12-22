# Dokumentacja użytkownika / User guide

*Polski poniżej, English further down.*

---

## Polski

### 1. Instalacja

```bash
git clone https://github.com/homoklikus/RTX-Remix-Linux.git
cd RTX-Remix-Linux
tools/bootstrap.sh        # źródła, zależności, budowa, szybki test (kilka godzin przy pierwszej budowie)
tools/run-toolkit.sh      # uruchomienie Toolkitu
```

Wszystko, co pobiera i buduje bootstrap, trafia do `./.data`. Komponenty NVIDIA (Kit, NGX, DLSS)
są pobierane kanałami NVIDIA; ich licencje akceptuje użytkownik.

### 2. Ustawienia specyficzne dla Linuksa

| Ustawienie | Gdzie | Domyślnie | Uwagi |
|---|---|---|---|
| Częstotliwość odświeżania interfejsu | Preferencje → HdRemix Renderer | 60 Hz | 30 Hz oszczędza energię (GPU ok. 79 W zamiast 112 W), ale kliknięcia reagują wolniej; 120 Hz i „Bez ograniczenia” dają szybszą reakcję kosztem mocy i szybszego przyrostu pamięci sterownika (A7). Zmiana działa od razu. |
| Pula urządzeń Vulkan | Preferencje → HdRemix Renderer → Pula urządzeń (po ponownym uruchomieniu); także `--/exts/lightspeed.hydra.remix/devicePool=false` lub `RTX_HDREMIX_DEVICE_POOL=0` | włączona | Ponowne otwarcie projektu 0,22 s zamiast 2,9 s; brak wycieku sterownika przy każdym otwarciu. |
| `RTX_KIT_MAIN_LOOP_LIMIT` | zmienna środowiskowa | — | Nadpisuje limit pętli na czas jednego uruchomienia (np. do testów), nie zmienia zapisanej preferencji. `0` = bez ograniczenia. |

### 3. Gra → projekt → mod

1. Skopiuj grę Direct3D 9 do osobnego katalogu i dodaj runtime Remix dla Windows
   (`d3d9.dll` i `.trex/`), tak jak na Windows.
2. Przechwyć scenę przez Wine:
   ```bash
   tools/game/remix_wine_run.sh --prefix ~/remix-prefix --no-replacements --capture-frame 900 \
       --timeout 240 /ścieżka/do/gry/Gra.exe
   ```
   Skrypt wypisze nowe przechwycenia z `<katalog gry>/rtx-remix/captures`.
3. W Toolkicie utwórz projekt i wskaż katalog `rtx-remix` gry (ścieżka linuksowa).
4. Edytuj, zapisz i spakuj mod (Mod Packaging). Pakiet trafia do `rtx-remix/mods/`.
5. Uruchom grę bez `--no-replacements` – runtime wczyta mod.

Gry testowe (bezpłatne za zgodą Epic): `tools/game/fetch_unreal_games.sh <katalog>` pobiera
Unreal Tournament GOTY, Unreal Gold i łatki OldUnreal z kontrolą SHA-256;
`tools/game/install_oldunreal_game.sh <ut|unreal> <iso> <łatka.zip> <cel>` instaluje grę i ustawia
renderer Direct3D 9 (płyta domyślnie wybiera renderer programowy, z którym Remix nic nie widzi).

Uwagi:
- Proton (GE-Proton 10/11) jeszcze nie działa: most startuje, ale klatki nie docierają do okna.
  Użyj Wine (testowane: wine-staging 12.0-rc3).
- Gry Unreal po przerwaniu (np. przez `--timeout`) zostawiają `System/Running.ini` i przy następnym
  starcie pytają o tryb awaryjny. Usuń lub przenieś ten plik przed kolejnym uruchomieniem.

### 4. VR

- **OpenXR:** runtime wybiera loader OpenXR (`XR_RUNTIME_JSON` albo konfiguracja systemu).
  `RTX_OPENXR=0` wyłącza zapytanie.
- **OpenVR:** działa, gdy aplikacja sama załadowała `libopenvr_api.so`, albo gdy `RTX_OPENVR_API`
  wskazuje tę bibliotekę. Runtime OpenVR wybiera plik `openvrpaths.vrpath` (lub
  `VR_PATHREG_OVERRIDE`): SteamVR albo OpenComposite na dowolnym runtime OpenXR. Sprawdzono
  negocjację rozszerzeń Vulkan z OpenComposite na Monado z symulowanym HMD; na prawdziwych goglach
  nie testowano.

### 5. Remix API w programach natywnych

```c
remixapi_LinuxWindow window = { REMIXAPI_LINUX_WINDOW_PLATFORM_X11, display, xwindow, NULL, 1280, 720 };
remixapi_StartupInfo info = { REMIXAPI_STRUCT_TYPE_STARTUP_INFO };
info.hwnd = (remixapi_HWND) &window;     // struktura musi istnieć aż do Shutdown
api.Startup(&info);
// co klatkę: SetupCamera, DrawInstance, DrawLightInstance ..., potem
window.width = w; window.height = h;     // po zmianie rozmiaru okna
api.Present(NULL);
api.Shutdown();
```

Na Waylandzie: `REMIXAPI_LINUX_WINDOW_PLATFORM_WAYLAND`, `display` = `wl_display*`,
`waylandSurface` = `wl_surface*`. Bez okna (`hwnd = NULL` lub `forceNoVkSwapchain`) obraz jest
dostępny przez `dxvk_GetExternalSwapchain` (Present czeka na koniec klatki, więc semafory są 0).
Przykład: `tools/native/tests/remixapi_startup_test.cpp`.

### 6. Rozwiązywanie problemów

- Log runtime'u: `rtx-remix/logs/remix-dxvk.log` w katalogu roboczym (dla gier – obok pliku exe).
- Sporadyczna awaria przy starcie (SIGSEGV w `libnvidia-glcore`): znany błąd sterownika (A1);
  uruchom ponownie. Toolkit ogranicza ryzyko ustawieniem `compileSafety=startup`.
- Rosnące zużycie pamięci w długiej sesji: część pochodzi ze sterownika (A7), zob. `docs/etap-9.md`.

---

## English

### 1. Installation

```bash
git clone https://github.com/homoklikus/RTX-Remix-Linux.git
cd RTX-Remix-Linux
tools/bootstrap.sh        # sources, dependencies, build, quick check (hours on the first build)
tools/run-toolkit.sh      # start the Toolkit
```

Everything the bootstrap downloads and builds goes to `./.data`. NVIDIA components (Kit, NGX,
DLSS) come through NVIDIA's own channels; you accept their licences.

### 2. Linux-specific settings

| Setting | Where | Default | Notes |
|---|---|---|---|
| Interface Frame Rate | Preferences → HdRemix Renderer | 60 Hz | 30 Hz saves power (GPU about 79 W instead of 112 W) but clicks respond more slowly; 120 Hz and Unlimited respond faster at the cost of power and faster driver memory growth (A7). Applies at once. |
| Vulkan device pool | Preferences → HdRemix Renderer → Device Pool (after a restart); also `--/exts/lightspeed.hydra.remix/devicePool=false` or `RTX_HDREMIX_DEVICE_POOL=0` | on | Project reopen 0.22 s instead of 2.9 s; no driver leak on every reopen. |
| `RTX_KIT_MAIN_LOOP_LIMIT` | environment variable | — | Overrides the loop limit for one run (for tests) without changing the saved preference. `0` = unlimited. |

### 3. Game → project → mod

1. Copy a Direct3D 9 game to its own folder and add the Windows Remix runtime (`d3d9.dll` and
   `.trex/`), as on Windows.
2. Capture a scene under Wine:
   ```bash
   tools/game/remix_wine_run.sh --prefix ~/remix-prefix --no-replacements --capture-frame 900 \
       --timeout 240 /path/to/game/Game.exe
   ```
   The script lists the new captures in `<game dir>/rtx-remix/captures`.
3. In the Toolkit, create a project with the game's `rtx-remix` folder (a Linux path).
4. Edit, save and package the mod (Mod Packaging). The package goes to `rtx-remix/mods/`.
5. Start the game without `--no-replacements`: the runtime loads the mod.

Test games (free with Epic's permission): `tools/game/fetch_unreal_games.sh <dir>` downloads
Unreal Tournament GOTY, Unreal Gold and the OldUnreal patches with SHA-256 checks;
`tools/game/install_oldunreal_game.sh <ut|unreal> <iso> <patch.zip> <dest>` installs a game and
selects the Direct3D 9 renderer (the disc selects the software renderer, which Remix cannot see).

Notes:
- Proton (GE-Proton 10/11) does not work yet: the bridge starts, but no frame reaches the window.
  Use Wine (tested: wine-staging 12.0-rc3).
- Unreal games that were stopped (for example by `--timeout`) leave `System/Running.ini` and ask
  about safe mode on the next start. Remove or move that file before the next run.

### 4. VR

- **OpenXR:** the runtime uses the OpenXR loader (`XR_RUNTIME_JSON` or the system setting).
  `RTX_OPENXR=0` skips the query.
- **OpenVR:** active when the application has loaded `libopenvr_api.so` itself, or when
  `RTX_OPENVR_API` names that library. The OpenVR runtime comes from `openvrpaths.vrpath` (or
  `VR_PATHREG_OVERRIDE`): SteamVR, or OpenComposite on any OpenXR runtime. Vulkan extension
  negotiation was verified with OpenComposite on Monado's simulated HMD; real headsets were not
  tested.

### 5. Remix API in native programs

See the C example in the Polish section above: fill a `remixapi_LinuxWindow`, pass it in
`remixapi_StartupInfo::hwnd`, call `Present` every frame (update `width`/`height` after a resize)
and `Shutdown` at the end. Without a window, `dxvk_GetExternalSwapchain` returns the output image.
Full example: `tools/native/tests/remixapi_startup_test.cpp`.

### 6. Troubleshooting

- Runtime log: `rtx-remix/logs/remix-dxvk.log` in the working directory (for games, next to the
  executable).
- Occasional crash at start (SIGSEGV in `libnvidia-glcore`): a known driver bug (A1); start again.
  The Toolkit lowers the risk with `compileSafety=startup`.
- Memory growing in a long session: part of it comes from the driver (A7), see `docs/etap-9.md`.
