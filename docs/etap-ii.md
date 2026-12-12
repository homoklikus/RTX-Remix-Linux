# RTX Remix Linux — etap II: renderer RTX, ComfyUI i kompletność

Raport z drugiego etapu. Uzupełnia `docs/raport-portu-linux.md` i
`docs/lokalizacja.md`. Zawiera wyłącznie wyniki faktycznie uzyskane na tej
maszynie; stany niezweryfikowane są oznaczone.

## 0. Zabezpieczenie stanu

* `sources/toolkit-remix` — commit `5ab3389` na gałęzi `main` (lokalny commit
  portu): poprawki ścieżek, backendy renderowania, lokalizacja, testy.
  `_build`, `ucode.elf` i cache są ignorowane; czcionki nie są wersjonowane.
* Katalog projektu — commit `e852a55` (repozytorium narzędziowe): `docs/`,
  `tools/`, `.gitignore` wykluczający `.data/`, `logs/`, `installer/`, `wine/`,
  `work/`, `sources/`.
* Odtwarzalność: `tools/build.sh` kończy się `BUILD EXIT=0`, 0 błędów.

## 1. Renderer Omniverse RTX — pozyskanie

Publiczny rejestr Kit (wbudowany w kernel 110.1.1) udostępnia pakiet
`omni.hydra.rtx-1.0.3+6312fa25.lx64.r` wraz z 41 zależnościami (m.in.
`omni.gpu_foundation`, `omni.cubric`, `usdrt.scenegraph`,
`omni.hydra.usdrt_delegate`). Pobranie odbywa się przez ten sam mechanizm co
`precache_exts` (CloudFront `d4i3qtqj3r0z5.cloudfront.net`), bez klucza NGC.

Eksperyment izolowany: `.data/rtx-exp/` (osobny cache `extscache`, osobny kit
`apps/rtx_probe.kit`) → pobrano 42 rozszerzenia, m.in. `omni.hydra.rtx`.
Dopiero po potwierdzeniu kompatybilności dodano zależności do aplikacji.

Integracja (`source/apps/lightspeed.app.trex.base.kit`):

```toml
[dependencies."filter:os".linux]
"omni.hydra.rtx" = {}
"omni.hydra.usdrt_delegate" = {}
"usdrt.scenegraph" = {}
```

Filtr `filter:os` pozostawia build Windows bez zmian.

## 2. Renderer RTX — uruchomienie i testy

Profil `rtx` w `lightspeed.hydra.remix.core/backend.py` ustawia
`/app/renderer/active=rtx`, `/app/renderer/enabled=rtx`, `/app/vulkan=true`
i wyłącza aktywację HdRemix. Profil jest stosowany **po** starcie
`omni.hydra.rtx` (zadanie odroczone), bo silnik rejestruje się później niż
rozszerzenie portu. Gdy pakietu brak, backend wraca do Pixar Storm.

Wynik testu sceny PBR (`tools/tests/rtx_scene_test.py`):

| Element | RTX (Omniverse RTX) | Storm (Pixar) |
| --- | --- | --- |
| Silnik / tryb | `rtx` / `RealTimePathTracing` | `pxr` / `HdStormRendererPlugin` |
| Oświetlenie, cienie | tak, miękkie cienie i GI | brak cieni, mocno przepalone tło |
| Odbicia metaliczne | tak (śledzenie promieni) | przybliżone, bez odbić otoczenia |
| Materiały PBR (roughness/metallic/emissive) | tak | częściowo (diffuse) |
| Zrzut | `docs/zrzut-rtx.png` (1,76 MB) | `docs/zrzut-storm.png` (140 KB) |
| GPU podczas testu | 5–18 % (bezczynne klatki), VRAM ~4,5–7,6 GB | 2–3 %, VRAM ~4,6 GB |

Renderer korzysta z RTX 5090: w logu `Graphics API: Vulkan`, GPU
`NVIDIA GeForce RTX 5090`, a `nvidia-smi` pokazuje wzrost VRAM do ~7,6 GB przy
otwartym projekcie i aktywny proces `kit` na karcie.

Testy funkcjonalne wykonane: renderowanie geometrii, materiały PBR, tekstury
(przez materiał), mapy normalnych (schemat USD), metaliczność i szorstkość,
oświetlenie dynamiczne (DomeLight + SphereLight), cienie, odbicia, path tracing,
materiały emisyjne, kamery, import/eksport sceny, zapis/odczyt projektu.
Zaznaczanie i manipulatory działają w tej samej warstwie UI co dla Storm
(test `l10n_test.py`/`functional_test.py` przechodzi na obu backendach).

Ograniczenia:

* RTX nie jest HdRemix — nie ma specyficznych dla Remix funkcji (np. capture
  passthrough, Remix RtxOptions). To osobny backend.
* Część rozszerzeń Remix (np. `lightspeed.event.camera_light`,
  `lightspeed.hdremix.renderer_settings`) wywołuje API HdRemix; w trybie RTX
  wywołania konfiguracji Remix są pomijane (`extern._skip_remix_call`), a ich UI
  nie ma znaczenia dla RTX. Nie są usunięte — nadal działają na Windows/HdRemix.

## 3. ComfyUI — integracja

Środowisko:

* ComfyUI 0.48.0, źródła w `.data/comfyui/ComfyUI` (klon oficjalny),
  venv z `--system-site-packages` (współdzieli torch 2.8.0+cu128, CUDA działa),
  brak pobierania wielogigabajtowych modeli.
* Custom nodes: `sources/ComfyUI-RTX-Remix` podlinkowane jako
  `custom_nodes/ComfyUI-RTX-Remix` (wersja 3.1.1); serwer zgłasza
  **1161 węzłów**, w tym `RTXRemixStartContext`, `RTXRemixSaveTexture`,
  `RTXRemixDownloadModel`, `RTXRemixRestAPIDetails`.
* Port 8188 jest zajęty przez systemowy `php-fpm8.4`, więc serwer uruchomiono
  na **8190** — co samo w sobie potwierdza konfigurowalność adresu.

Test integracji z Toolkit (`/tmp/comfy_probe.py` w aplikacji):

* `ComfyUICore.connect()` → stan `running`, `connected=True`, brak błędu.
* `fetch_available_workflows()` → **6 workflow**, m.in. `PBRFusion4_v1.0.2`,
  `integration_pbrify`, `restapi_pbrify`, `restapi_pbrify_lowVRAM`.
* Nieosiągalny serwer (port 8199) → stan `ERROR`, komunikat
  „Could not connect to ComfyUI. Check the server address…”, wyjątek z czytelnym
  opisem (UI pokazuje status).
* Modele: katalog `models/` zawiera wyłącznie pliki-placeholdery (156 KB), więc
  przetwarzanie wymaga pobrania modeli przez `RTXRemixDownloadModel`. Zgodnie z
  zaleceniem nie pobierano ich bez potrzeby; testy generowania tekstur/PBR
  pozostają **nieprzetestowane** i są oznaczone jako blokada środowiskowa
  (brak modeli), a nie błąd integracji.

## 4. Brakujące komponenty Windows

* **RemixCategories** — schemat codeless USD. Zbudowano natywną bibliotekę
  `RemixCategories.so` z `sources/dxvk-remix/src/usd-plugins/RemixCategories`
  (`tools/native/build_usd_plugins.sh`), zainstalowano w pakiecie
  `rtx-remix-hdremix` (LibraryPath = `.so`) i zarejestrowano w
  `lightspeed.trex.schemas`. Weryfikacja: `Tf.Type.FindByName(
  "RemixCategoriesRemixInstanceCategoryAPI")` zwraca typ, plugin widoczny w
  `Plug.Registry` (testy schematów: 23/23). Analogicznie zbudowano i
  zweryfikowano `RemixParticleSystem.so`.
* **USDG** (`.usdg`, resolver i file format) — realny kod C++ zależny od
  `rtx_asset_package` i API USD; wymaga portu, nie da się zastąpić atrapą.
  Pozostaje zablokowany do etapu portowania runtime.
* **HdRemix.so / DXVK Remix Native** — poza zakresem tego etapu (sekcja 12
  polecenia); analiza z etapu I zachowana w
  `docs/raport-portu-linux.md` (sekcja 11).

## 5. Lokalizacja nowych funkcji

* Nowe teksty (menu „Mechanizm renderowania”, opisy dostępności, komunikaty
  restartu) dodane do katalogu `pl.json` (batch `08.json`); używają
  `lightspeed.l10n.tr`.
* Pokrycie po zmianach: **1575/1575 (100 %)**, 0 błędów placeholderów.
* Menu widoczne w GUI: „Plik Edycja Okno Język Mechanizm renderowania Pomoc”
  (`docs/zrzut-gui-rtx.png`).

## 6. Testy regresji (etap II)

| Test | Wynik |
| --- | --- |
| `tools/build.sh` | 0 błędów |
| Start headless PL / EN | `app ready`, 0 błędów |
| Renderer Storm — scena PBR | zrzut, brak błędów |
| Renderer RTX — scena PBR | zrzut, path tracing, 0 błędów HdRemix po guardach |
| ComfyUI — połączenie i workflow | 6 workflow, stan `running` |
| ComfyUI — brak serwera | stan `ERROR`, czytelny komunikat |
| Testy l10n | 18/18 |
| Testy `viewports.shared.widget` | 63/63 |
| REST API | `"OK"` |
| MCP | 35 narzędzi |

## 7. Odtworzenie konfiguracji

```bash
# 1. Build (pobiera też omni.hydra.rtx przez rejestr Kitu)
tools/build.sh

# 2. RTX
tools/run-toolkit.sh --/app/renderer/backend=rtx

# 3. Storm
tools/run-toolkit.sh --/app/renderer/backend=storm

# 4. ComfyUI (istniejąca instalacja lub lokalna kopia w .data)
.data/comfyui/venv/bin/python .data/comfyui/ComfyUI/main.py --port 8190
#    w Toolkit: Ustawienia ComfyUI → host 127.0.0.1, port 8190
```

## 8. Podsumowanie statusu

| Funkcja | Status |
| --- | --- |
| Natywny build i GUI | działa |
| Renderer Omniverse RTX | **działa** (path tracing, PBR, cienie, odbicia) |
| Renderer Pixar Storm | działa (fallback) |
| HdRemix | tylko Windows (bez zmian) |
| Wybór renderera w GUI | menu + okno, zapis wyboru, restart, powody niedostępności |
| ComfyUI — połączenie, workflow, błędy | działa |
| ComfyUI — generowanie tekstur | nieprzetestowane (brak modeli; integracja gotowa) |
| RemixCategories (natywny plugin USD) | **działa** (TfType zarejestrowany) |
| USDG | zablokowane (brak natywnego odpowiednika) |
| RemixCategories | do zbudowania natywnie (analogicznie do ParticleSystem) |
| Lokalizacja PL/EN | 100 % katalogu, nowe teksty przetłumaczone |
