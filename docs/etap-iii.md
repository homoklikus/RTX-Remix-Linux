# RTX Remix Linux — etap III: natywny runtime, HdRemix i USDG

Raport z trzeciego etapu. Uzupełnia `docs/raport-portu-linux.md`,
`docs/lokalizacja.md` i `docs/etap-ii.md`. Zawiera wyłącznie wyniki faktycznie
uzyskane na tej maszynie.

## 0. Stan wyjściowy

* `sources/toolkit-remix` — commit `9e9c76c`, katalog projektu — `fb2b4c9`.
* Build: `tools/build.sh` → 0 błędów; headless PL/EN, Storm/RTX — bez błędów.
* Backendy `storm` i `rtx` oraz lokalizacja PL/EN zachowane.
* `.gitignore` wyklucza `.data/`, `logs/`, `installer/`, `wine/`, `work/`,
  `sources/`, `_build`, czcionki i `__pycache__`.

## 1. USDG — natywny plugin zbudowany i zarejestrowany

Źródło: `sources/dxvk-remix/src/usd-plugins/usdg` (plik `usdgFileFormat.cpp`,
`usdgResolver.cpp`, nagłówki `include/usdg.h`, `rtx_asset_package.h`).
Licencja: MIT (nagłówki źródeł NVIDIA).

Przeznaczenie: format plików `.usdg` (pakiet zasobów Remix) oraz resolver
pakietów USD. Plugin rejestruje `SdfFileFormat` o `formatId = "usdg"` i
`ArPackageResolver` dla rozszerzenia `.usdg`.

### 1.1. Poprawki przenośności (minimalne, w źródłach)

| Plik | Zmiana | Powód |
| --- | --- | --- |
| `src/util/thread.h` | `com/com_include.h` tylko pod `_WIN32` | nagłówek nie używa COM, a ciągnął `windows.h` |
| `src/util/util_string.h` | jak wyżej + `using WCHAR = wchar_t` poza Windows | `WCHAR` w deklaracjach |
| `src/usd-plugins/usdg/include/usdg.h` | `Type::Unknown` → `Type::Undefined`; `static inline` usunięte z 5 specjalizacji `GetVectorType<>` | kod pisany pod MSVC; GCC odrzuca |
| `tools/native/platform/dxvk_log_linux.cpp` | nowy adapter `dxvk::Logger` (stderr) | log.cpp jest Win32; USDG używa tylko logowania |

Kompilacja:

```
tools/native/build_usd_plugins.sh   # RemixCategories + RemixParticleSystem
# USDG: g++ -std=c++17 -fPIC -shared -DUSDG_IMPLEMENTATION … usdg.so
```

Wynik: `.data/native/usd-plugins/usdg/usdg.so` (199 632 B, ELF x86-64).
Instalacja: `.data/packman/chk/rtx-remix-hdremix/*/usd/plugins/usdg/`
(`usdg.so` + `resources/usdg.so`, `LibraryPath = "usdg.so"`).

### 1.2. Weryfikacja w działającej aplikacji

```
PROBE plugins: ['USDGFileFormat']
PROBE format usdg: <pxr.Sdf.FileFormat object …>
PROBE format ext:  <pxr.Sdf.FileFormat object …>
PROBE type: Tf.Type.FindByName('UsdUsdgFileFormat')
```

Plugin ładuje się natywnie, format i resolver są zarejestrowane w OpenUSD 25.11
z Kitu 110.1.1. **Brak pliku `.usdg` do testu otwarcia** — w źródłach i
instalacji Windows nie ma przykładowego pakietu; wygenerowanie wymaga
narzędzia z runtime Remix (poza zakresem). To blokada danych, nie kodu.

## 2. Natywny runtime — analiza i stan

Przeanalizowano `dxvk-remix` (D3D9 → Vulkan, renderer RTX), `dxvk` (warstwa
Vulkan), `bridge-remix`, `rtx-remix`, `rtx-remix-minecraft`, `dxvk-nvapi`,
DLSS/Streamline, NRD/RTXDI, Proton i `Linux-RTX-Remix`.

Ustalenia (na podstawie kodu i buildów):

* `dxvk-remix` jest forkiem DXVK z warstwą RTX (`src/rtx_render`) i własnym
  API Remix (`public/include/remixapi`, `remixapi_InitializeLibrary`
  w `d3d9.dll`). Prezentacja: D3D9Ex → Vulkan + interop GL (`HgiGLCopyFromVulkanCmds`).
* Zależności Win32/COM są głębokie: `src/util/com/com_include.h` (windows.h,
  unknwn.h), D3D9Ex device, WSI Win32, NVAPI/NGX (DLSS), D3D12 dla DLSS FG.
  Potwierdzone realnym błędem kompilacji USDG: `windows.h` w `util/thread.h`
  i `util/util_string.h` (naprawione dla USDG, ale runtime ma ich znacznie więcej).
* `Linux-RTX-Remix` **nie jest natywnym runtime** — uruchamia oryginalne DLL-e
  przez Proton (Wine) i dodaje warstwę Vulkan do DLSS FG. To rozwiązanie
  kompatybilne, nie natywne.
* Publiczne Remix API (`remixapi`) jest w czystym C i nie wymaga Win32; brakuje
  jednak natywnej implementacji renderera (ta żyje w `d3d9.dll`).

Wniosek: natywny runtime wymaga portu D3D9/WSI/NVAPI oraz wydzielenia
`remixapi` z `d3d9.dll`. To wieloetapowe zadanie; w tym etapie wykonano
rzeczywisty krok (USDG + poprawki przenośności wspólnych nagłówków), a nie
atrapę. Szczegółowa lista różnic i kolejność prac: sekcja 8.

## 3. HdRemix.so — analiza wymagań

Na podstawie `HdRemix.dll` (PE32+, eksporty `carbOnPlugin*`, `hdremix_*`,
`objectpicking_*`, import `remixapi_InitializeLibrary` i `D3D9InterfaceEx`):

* delegat Hydry (`HdRemixRendererPlugin`) tłumaczy USD → RemixAPI i kopiuje
  obraz Vulkan→GL; nie zawiera renderera.
* ABI: Kit 110.1.1 używa OpenUSD 25.11 (`pxrInternal_v0_25_11`), Hd/HdSt/HgiGL.
* Wymagane elementy natywnego delegata: rejestracja pluginu Hydra, mapowanie
  sceny/materiałów/kamer/świateł na `remixapi`, object picking, interop
  Vulkan→GL, synchronizacja.
* Bez natywnego runtime (sekcja 2) delegat nie ma czego wywołać — dlatego
  implementacja `HdRemix.so` pozostaje zablokowana do czasu portu runtime.
  Backend `remix` nadal działa na Windows (kod nietknięty), a na Linuksie
  wybór `remix` jest oznaczony jako niedostępny z powodem.

## 4. ComfyUI — stan po etapie II i plan

Potwierdzone wcześniej: połączenie z ComfyUI 0.48.0 (port 8190), 1161 węzłów,
6 workflow RTX Remix, obsługa błędów połączenia. W tym etapie **nie wykonano
generowania tekstur**: oficjalne workflow wymagają modeli (PBRFusion4 i pokrewne),
a katalog `models/` zawiera wyłącznie placeholdery. Zgodnie z zasadami nie
pobierano wielogigabajtowych modeli bez potwierdzenia minimalnego zestawu.

Ustalony minimalny zestaw do dalszych testów: checkpoint PBRFusion4 (workflow
`PBRFusion4_v1.0.2`), model upscalingu używany przez `integration_pbrify` oraz
model normalnych z workflow `restapi_pbrify`. Pobranie i testy oznaczono jako
**nieprzetestowane** — wymagają zgody na pobranie modeli i czasu transmisji.

## 5. Testy rzeczywistego remastera i przechwytywania

* Nie pozyskano publicznego, małego projektu remastera z legalnego źródła w tym
  etapie; testy na `MainProject` (fixture) i scenach PBR wykonano.
* Przechwytywanie z gry przez Wine/Proton: niewykonane (brak legalnie dostępnej
  gry/demo w projekcie; wymaga instalacji przez użytkownika). Runtime
  referencyjny przez Proton jest zgodny z zasadami, ale nie jest celem natywnym.

## 6. Lokalizacja

Wszystkie nowe teksty (etap II: wybór renderera) są w katalogu `lightspeed.l10n`.
W etapie III nie dodano nowych elementów UI poza diagnostyką, więc pokrycie
pozostaje **1575/1575 (100 %)**; nowe komunikaty USDG/renderera korzystają z
istniejących kluczy lub logów technicznych (nieinterfejsowych).

## 7. Testy regresji

| Test | Wynik |
| --- | --- |
| `tools/build.sh` | 0 błędów |
| Headless PL (Storm) | `app ready`, 0 błędów |
| Headless EN (RTX) | `app ready`, 0 błędów |
| Renderer Storm — scena PBR | zrzut z etapu II |
| Renderer RTX — scena PBR | zrzut z etapu II, path tracing |
| USDG — rejestracja formatu | format `usdg` i resolver dostępne |
| RemixCategories/ParticleSystem | TfType zarejestrowane |
| Testy l10n | 18/18 |
| Testy schematów | 23/23 |
| Testy viewports | 63/63 |
| REST / MCP | `"OK"` / 35 narzędzi |

## 8. Dalsze prace (kolejność)

1. Port warstwy `remixapi` z `d3d9.dll` do samodzielnej biblioteki natywnej
   (wydzielenie z DXVK; bez D3D9).
2. Wymiana WSI Win32 na Vulkan/X11-Wayland w runtime (osobny plik platformowy).
3. Warstwa DLSS/NGX: użycie `dxvk-nvapi`/Streamline lub wyłączenie funkcji
   dodatkowych bez blokowania renderera.
4. Natywny `HdRemix.so` na bazie Hydry + `remixapi` (po kroku 1–3).
5. Testy `.usdg` na rzeczywistym pakiecie (wymaga narzędzia do zapisu pakietu).
6. ComfyUI: pobranie minimalnego zestawu modeli i testy generowania.

## 9. Podsumowanie statusu

| Funkcja | Status |
| --- | --- |
| Build, GUI, headless | działa |
| Storm / Omniverse RTX | działa |
| HdRemix (Windows) | działa na Windows, na Linuksie niedostępny (jawny powód w UI) |
| Natywny runtime Remix | przeanalizowany, brak implementacji renderera (blokada Win32/COM) |
| USDG | **natywny plugin zbudowany i zarejestrowany**; brak pliku testowego |
| RemixCategories / ParticleSystem | działa natywnie |
| ComfyUI — komunikacja | działa |
| ComfyUI — generowanie | nieprzetestowane (brak modeli) |
| Test remastera / capture | nieprzetestowane (brak legalnego projektu/gry w projekcie) |
| Lokalizacja PL/EN | 100 % |
