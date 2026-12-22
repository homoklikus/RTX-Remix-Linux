# Etap 8 – cache potoków, brakujące funkcje, pamięć Toolkitu, cykl remasterowania

Gałęzie `stage-8` we wszystkich trzech repozytoriach. Punkt wyjścia: koniec etapu 7 z poprawką
sky compositora (dxvk-remix `1a08f70b`). Sprzęt: RTX 5090, sterownik 620.70.10, Debian 13.
Testy GPU uruchamiano pod `systemd-inhibit`. Sterownika ani konfiguracji systemu nie zmieniano.
Nic nie zostało opublikowane ani wysłane; wszystkie zmiany są w lokalnych commitach.

Dane etapu: `.data/diag/stage8-20261220/` (binarki zamrożone w `bin/`).

## 0. Przepisanie historii i reset cache (przed etapem)

- Za zgodą użytkownika przepisałem historię wszystkich gałęzi i tagów (usunięcie nazwy
  użytkownika ze starych commitów, `git filter-branch`) i wypchnąłem ją wymuszonym pushem na
  GitHub (7 gałęzi, 8 tagów). Mapowanie stary→nowy commit: `.data/tmp/filter-branch.log`;
  stan sprzed przepisania: `.data/tmp/pre-rewrite-refs.txt`, kopie `backup/20261220-stage7-followup`.
  Skróty commitów w raportach etapów 1–7 odnoszą się do historii sprzed przepisania.
- Oba pliki cache DXVK (`kit.dxvk-cache`, `remix_windowed_render.dxvk-cache`) skopiowałem z
  sumami SHA-256 do `.data/diag/dxvk-cache-before-reset-20261220/` i dopiero potem usunąłem
  (zatwierdzone). Innych danych nie usuwałem.

## 1. Zarządzanie cache potoków (§1)

Zmiany (dxvk-remix `a5049fa4`, toolkit-remix `8b596dd`):

- **Wersjonowanie.** Obok pliku cache powstaje `<cache>.meta` z identyfikatorem runtime
  (`rtx_state_cache_build_id.h`, generowany przy budowie z wersji źródeł). Plik bez
  identyfikatora albo z innym identyfikatorem nie jest wczytywany, tylko przenoszony do
  `<cache>.prev` (nie kasowany). Wpisy w niezgodnym formacie odrzucał już DXVK; nowa jest
  ochrona przed wpisami poprawnymi formalnie, ale pochodzącymi ze starszego runtime.
- **Limit wariantów.** `DXVK_STATE_CACHE_MAX_VARIANTS` (domyślnie 1024 na kombinację shaderów):
  przy wczytaniu zostają najnowsze warianty, nadmiar liczy się jako wpisy nieważne, co wymusza
  przepisanie pliku. Chroni przed powtórką błędu sky compositora (35 tys. wariantów).
- **Czyszczenie z ustawień.** Toolkit (Linux): Preferencje → Pipeline Cache → „Clear Pipeline
  Cache on Next Start”. Ustawienie trwałe jest zużywane przy następnym starcie
  (`DXVK_STATE_CACHE_RESET=1` dla tego procesu), stary plik idzie do `.prev`. PL/EN.

Weryfikacja:

| Test | Wynik |
|---|---|
| offscreen: stary cache bez meta → `.prev`, meta zapisane; drugi start zachowuje cache; reset na żądanie | PASS |
| offscreen: stary cache 35 tys. wpisów → limit wariantów zostawił 1 098, odrzucił 34 385 | PASS |
| Toolkit `remix_features` ×4: pierwszy start (migracja), zwykły start, żądanie z ustawień, start po żądaniu | PASS ×4; w `user.config.json` przybył jeden klucz |
| soak Toolkitu 2,5 h | `kit.dxvk-cache` stałe: 4 826 B (46 wpisów) |
| `run_runtime_features_check.sh` (cache, capture, visible set, MessageChannel, remixapi) | wszystkie PASS; jedno uruchomienie cache2 padło na awarii A1 (eglcore) — skrypt raportuje takie awarie jako FAIL, nie ukrywa ich |

## 2. Pozostałe braki funkcjonalne (§2)

| Funkcja | Stan | Dowód |
|---|---|---|
| Eksport widocznego zbioru | zrobione: gniazdo abstrakcyjne `@RemixVisibleSetDump`, ten sam kontrakt (uint64 LE) co na Windows; narzędzie `tools/diag/remix_visible_set_request.py` | requestId 4242: 4 instancje, trafienie w środku, obraz powierzchni; 4243 z detail=1 |
| MessageChannel | zrobione: datagramy tekstowe do `@RemixMessageChannelClient`, stabilne id 0xC000+ | odebrane `UWM_REMIX_UIACTIVE_MSG 1 0` |
| RemixAPI | `remixapi_dxvk_SetDefaultOutput` (Linux) i `remixapi_native_CopyRenderingOutput` | kopia obrazu wyjściowego identyczna (PSNR 99) |
| Przechwytywanie scen natywnym runtime | działa (`DXVK_RTX_CAPTURE_ENABLE_ON_FRAME`; wymaga `rtx.enableReplacementAssets = False`) | USD 33 KB |
| Gry Windows przez Wine | działa: `tools/game/remix_wine_run.sh` (Wine/Proton, przechwycenie w klatce N, instalacja runtime) | `capture_2026-12-20_16-16-27.usd` (RemixSample.exe, oryginalny runtime) |
| Proton | nieprzetestowany (nie jest zainstalowany) | — |
| DLSS-NR (3D-Guided Neural Rendering) | brak: zamknięty model generatywny, bez SDK dla Linuksa; nie ma uczciwego „odpowiednika”, więc go nie deklaruję | ograniczenie komponentu zamkniętego |
| OpenVR | runtime używa OpenXR (Monado testowany w etapie 5); gry OpenVR mogą użyć OpenComposite | nieprzetestowane (OpenComposite nie jest zainstalowany) |
| `remixapi_Startup` z natywnym oknem | nie zrobione | — |

## 3. Pamięć Toolkitu (§3)

Wszystkie pomiary po poprawce stencila sky compositora i po resecie cache.

**Izolacja (20 min na wariant, przyrost sterty glibc w części roboczej):**

| Wariant | Sterta |
|---|---|
| A: Storm, bez edycji, viewport nie renderuje (z projektem) | +1 MB/h |
| B: Storm, bez projektu, bez edycji, viewport renderuje | +257 MB/h |
| C: edycje przez komendy (historia cofania) | +308 MB/h |
| D: edycje USD + tracemalloc | +280 MB/h |
| E: HdRemix + tracemalloc | +264 MB/h |

- Edycje, historia cofania, USD i renderer (Storm/HdRemix) nie zmieniają tempa wzrostu.
- Python nie jest właścicielem: tracemalloc pokazał ok. 2 MB przyrostu w 20 min, z czego połowa
  to sam tracemalloc.

**Właściciel (jemalloc, profile sterty co 5 min, `tools/diag/jeprof_diff.py`):**
- F (jak B): +81,4 MiB w 15 min, ok. 100% w `libnvidia-glcore.so.620.70.10`, wywoływane z
  `libcarb.graphics-vulkan.plugin.so` (zamknięty Kit) z renderowania klatki: `gpu.foundation`,
  `omni.hydra.pxr`, `omni.kit.renderer`, `carb.glinterop`.
- G (jak F, viewport wyłączony): +28,8 MiB w 15 min, ten sam właściciel, wywołania z pętli UI
  (`omni.kit.renderer`). Wzrost w A (glibc, z projektem) był płaski — tej różnicy nie wyjaśniłem.

**Obiekty Vulkan (`tools/diag/vk_object_count/`, warstwa niejawna włączana tylko zmienną
`RTXREMIX_VK_OBJECT_COUNT=1` w danym procesie, bo Kit czyści zmienne warstw):**
- H: liczba żywych obiektów każdego typu stała od 3,5 do 19,5 min; Kit wysyła ok. 2 000
  `vkQueueSubmit`/s. Kit nie gubi obiektów Vulkan.

**Minimalna reprodukcja bez Kita i Remixa (`tools/diag/vk_gl_interop_repro.c`):**
- Pusty bufor poleceń + `vkQueueSubmit` + fence: ok. 19 B pamięci hosta na submit, liniowo przez
  2,4 mln submitów (sterta 11,8 → 67,2 MB), bez nasycenia; ta sama sterta przy tej samej liczbie
  submitów niezależnie od tempa (200/s i 2 000/s); zwalniane przy `vkDestroyDevice`.
- Właściciel: `libnvidia-eglcore.so.620.70.10` (jemalloc).
- Kontrola: import pamięci Vulkan do OpenGL i eksport fd bez wzrostu.
- Wniosek: błąd sterownika (A7 w klasyfikacji), szkic raportu
  `docs/nvidia-driver-submit-memory-report-en.md` (niewysłany).

**Obejście (nie domyślne):** limit pętli głównej Kita
`--/app/runLoops/main/rateLimitEnabled=true --/app/runLoops/main/rateLimitFrequency=60`:
submity 2 003/s → 852/s, sterta 280 → 107 MB/h (przebieg I, przerwany po 12 min wyłączeniem
komputera; nachylenie z 4.–12. minuty). Wzrost spada proporcjonalnie do liczby submitów.
Nie włączyłem tego domyślnie: zmienia zachowanie pętli Kita względem Windows, a pomiar był
krótki. Do decyzji użytkownika.

**Własny runtime (renderer offscreen, scena testowa 640×360, ok. 400 kl./s):** ok. 507 submitów/s
(1,3 na klatkę). Przy 60 kl./s w grze daje to rząd 5 MB/h z tego błędu sterownika. RSS rósł
szybciej (ok. +9 MB między 2. a 5. minutą); przebieg był za krótki, żeby to rozdzielić — otwarte.

## 4. Stabilność (§4)

- `compileSafety=startup` pozostaje domyślne.
- **A1 po poprawce sky compositora** (`a1-after-reset/`): 40 przebiegów, 1 nieważny (moja edycja
  rozszerzeń w trakcie pracy Kita → przeładowanie), 3 awarie A1 (przebiegi 13, 18, 23) — wszystkie
  w czasie dużego obciążenia komputera innymi projektami użytkownika (load average ok. 18).
  A1 nie wynika z rozmiaru cache. Serię trzeba powtórzyć na bezczynnym komputerze — nie zrobione.
- **Koszt pierwszej klatki:** ok. 310 ms na klatkę 0 każdego nowego urządzenia (146 ms dla pustej
  sceny). Odpowiedź: pula urządzeń HdRemix (dxvk-remix `3daf8791`), opcjonalna
  (`RTX_HDREMIX_DEVICE_POOL=1`): niszczony delegat oddaje urządzenie, kontekst RTX i rejestrację API
  następnemu; obiekty sceny są usuwane przez API przed przekazaniem.

| `remix_features`, `scene_features`, `integration` | bez puli | z pulą |
|---|---|---|
| runda 1 | 169 s, 52 urządzenia, PASS | 64 s, 3 urządzenia (49 ponownych użyć), PASS |
| runda 2 | 170 s, 52 urządzenia, PASS | 64 s, 3 urządzenia (49 ponownych użyć), PASS |

  Pula zostaje opcjonalna, dopóki nie przejdzie soak z wielokrotnym otwieraniem projektu.
- Diagnostyka zawieszeń HdRemix bez zmian.

## 5. Pełny cykl remasterowania (§5)

`tools/tests/run_remaster_cycle.sh` (kopia gry testowej, nic poza katalogiem wyjściowym):

| Krok | Wynik |
|---|---|
| przechwycenie RemixSample.exe pod Wine (oryginalny runtime) | PASS |
| tekstury PBR z ComfyUI (PBRify, tekstura CC0) | PASS (albedo, normal, roughness, height) |
| projekt (`ProjectWizardCore`) | PASS |
| render HdRemix przed edycją | PASS |
| PNG → DDS natywnie (BC7 sRGB, BC5, BC4) | PASS |
| edycje: materiał PBR, transformacja siatki, światło | PASS |
| zapis i ponowne otwarcie (wszystkie trzy edycje odczytane) | PASS |
| render po edycji (średnia różnica 15,65) | PASS |
| pakowanie moda z RTX IO (`mod.usd`, `mod.pkg`) | PASS |
| gra z modem i bez pod Wine, porównanie zrzutów (50,6% pikseli różnych) | PASS |

- Pierwsze porównanie zrzutów było FAIL z winy skryptu (zrzut float16 nieobsługiwany przez
  Pillow → `tools/diag/dds_to_png.py`). W przebiegu bez moda zrzut ekranu powstał dopiero w drugiej
  próbie: wyzwalanie `DXVK_DUMP_SCREENSHOT_FRAME` nie jest w pełni deterministyczne (skrypt ponawia).

## 6. Regresja, ograniczenia, pakiet

**Pełna regresja** (`tools/tests/run_full_regression.sh`, `.data/diag/stage8-20261220/full-regression/`,
22.12, 23:45–00:26): 24 z 26 kroków i 18/18 rozszerzeń z testami jednostkowymi zaliczone,
w tym nowe kroki `runtime_features` (10/10 PASS) i `remaster_cycle` (wszystkie kroki PASS,
gra z modem: 51,6% pikseli różnych). Dwa kroki FAIL, oba przez awarię sterownika A1:

| Krok | Awaria | Powtórzenie (`full-regression-rerun/`) |
|---|---|---|
| `toolkit` → `remix_features` (rc 139) | `libnvidia-glcore + 0xe7224d`, wątek sterownika, Kit | PASS |
| `fg_quality` → wayland fg2 (rc 139) | `libnvidia-glcore + 0xe7234b`, wątek sterownika, renderer okienkowy | PASS (10/10 konfiguracji) |

Testów nie wyłączałem i progów nie zmieniałem. Zaliczone powtórzenie nie usuwa awarii: A1
pozostaje otwarte (2 awarie w tej regresji). W tym samym czasie na komputerze padał
wielokrotnie `gamescope` (37 zrzutów od 23:34, także przed regresją i po niej) — to nie jest
proces portu; tylko odnotowuję.

**Ograniczenia — błędy projektu (nasze, otwarte):**
- Pula urządzeń HdRemix opcjonalna: brak soaku z wielokrotnym otwieraniem projektu.
- RSS rendereru offscreen rósł szybciej, niż wyjaśnia A7 (krótki pomiar) — do zbadania.
- Wzrost sterty w wariancie G (viewport wyłączony, jemalloc) przy płaskim A (glibc) — niewyjaśnione.
- `DXVK_DUMP_SCREENSHOT_FRAME` nie zawsze wyzwala zrzut (skrypt cyklu ponawia).
- `remixapi_Startup` z natywnym oknem, Proton, OpenComposite: nieprzetestowane / niezrobione.
- Seria A1 na bezczynnym komputerze nie powtórzona.

**Ograniczenia — sterownik NVIDIA 620.70.10 (zamknięty):**
- A1: sporadyczny SIGSEGV w wątku sterownika przy starcie urządzenia (Kit, renderer okienkowy,
  offscreen). Ograniczany `compileSafety=startup`, nieusunięty.
- A7 (nowe): pamięć hosta na każde `vkQueueSubmit`, zwalniana przy `vkDestroyDevice`.
  Obejście opcjonalne: limit pętli głównej Kita.
- A2–A6 bez zmian (`docs/nvidia-findings-classification-en.md`).

**Ograniczenia — komponenty zamknięte (nie sterownik):**
- Kit / `carb.graphics-vulkan`: tempo submitów i czyszczenie zmiennych warstw Vulkan (dlatego
  warstwa diagnostyczna jest niejawna).
- DLSS-NR: zamknięty model bez SDK dla Linuksa — brak.
- Kompilator Slang NVIDIA (fork Remix) dostępny tylko jako Windows (Wine pozostaje referencją).

**Pakiet dla NVIDIA:** `.data/nvidia-report-package-draft-v8` + `.tar.gz`
(SHA-256 `789d6637cb409b34f62ecc430d35caa3afcf2ed7f82e86c76580dccfe679ad02`), nowy katalog
`reproducer-submit-memory/` (A7) i stosy obu awarii A1 z regresji. Kontrola prywatności: 0
trafień (plus ręczne wyszukanie nazwy użytkownika, hosta i `/media/`). Poprzednie pakiety
v1–v7 zachowane. Nic nie zostało wysłane.

**Łatki:** `patches/dxvk-remix` 82, `patches/toolkit-remix` 23; `git am` na czystych worktree od
commitów bazowych daje drzewa identyczne z gałęziami `stage-8`.

**Kopia:** `backup/20261222-stage8-complete/` — `root.bundle`, `dxvk-remix-port.bundle`,
`toolkit-remix-port.bundle` (gałęzie i tagi po przepisaniu historii, z lokalnym tagiem
`stage-8-complete`), sumy w `SHA256SUMS`, sprawdzone `git bundle verify` i klonem kontrolnym.
Nic nie zostało wypchnięte.

## Moje błędy w tym etapie

- Edycja rozszerzeń Toolkitu podczas pracy Kita (przeładowanie, przebieg A1 nr 1 nieważny).
- Test Toolkitu bez zmiennych sesji graficznej: Kit padł i obciął `user.config.json`
  (przywrócony z kopii).
- Ścieżki ze spacjami bez cudzysłowów utworzyły puste katalogi (sprawdzone, usunięte).
- Dwa razy `pkill`/`pgrep -f` ze wzorcem obecnym we własnej komendzie zabiło moją powłokę;
  przerwało to nieważny już przebieg testowy. Procesy kończę teraz po numerach PID.
- Trzy pierwsze przebiegi licznika obiektów Vulkan nie załadowały warstwy (Kit czyści zmienne
  warstw); katalogi zostawione z dopiskiem `layer-not-loaded`.
