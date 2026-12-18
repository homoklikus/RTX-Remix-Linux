# Etap 6 – NRD domyślnie, NRC na rdzeniach Tensor, SHaRC, pamięć, awarie, RTXDI, audyt

Gałęzie `stage-6` w trzech repozytoriach, punkt wyjścia: tag `stage-5-complete` i kopia
`backup/20261218-stage5-complete`. Sprzęt: RTX 5090, sterownik 620.70.10, KDE Plasma (Wayland).
Testy GPU uruchamiano pod `systemd-inhibit` (tylko czasowa blokada uśpienia). Sterownika ani
globalnej konfiguracji systemu nie zmieniano. Nic nie zostało opublikowane ani wysłane.

Zamrożone binarki rendera offscreen (`.data/diag/stage6-20261218/bin/`, sumy w `SHA256SUMS`):

| Binarka | Stan kodu |
|---|---|
| `s6a` | kopia NRD domyślnie (f8658749) |
| `s6c` | + presety nie podmieniają IS, diagnostyka SHaRC, backend Tensor Core NRC (3f2fff84) |
| `s6d` | + redukcja gradientów MLP i adaptacyjne iteracje (54204fc1) |
| `s6e` | + powrót do atomików (9a9efbf0) i adaptacyjne tłumienie (51611eed, później wycofane) |
| `s6f` | stan końcowy `5ca9534b`; z niego zbudowano też `HdRemix.so` do regresji |

## 1. NRD: kopia wejść domyślnie (§1)

- `RTX_NRD_COPY_INPUT` jest teraz domyślnie włączone. `RTX_NRD_COPY_INPUT=0` przywraca
  denoising w miejscu (f8658749).
- Cykl życia dodatkowych obrazów sprawdza `tools/diag/nrd_copy_lifecycle.sh` (binarka `s6a`,
  warstwa walidacji Khronos). Sprawdzono zmiany rozdzielczości, zmiany sceny i przełączanie
  backendu (NRD, DLSS-RR, DLSS-SR + NRD, bez denoisera) przez `OFFSCREEN_CONFIG_SWITCH`.
  - Wszystkie przebiegi rc=0, 0 błędów walidacji.
  - Kopie powstają tylko przy użyciu NRD: 18 (zmiany backendu), 30 (zmiany rozdzielczości),
    6 (scena statyczna), 0 bez NRD.
  - Kod zwalnia kopię, której wejście przestało być aliasem wyjścia, w następnym dispatchu.
    W testach ta ścieżka nie wystąpiła (0 zwolnień).
  - Gdy NRD przestaje być wywoływany, kopie zostają do `destroyResources()`, czyli ok. 100 MB
    przy 1920×1080. Zostawiono tak świadomie: zwalnianie przy każdej zmianie backendu
    oznaczałoby ponowne alokacje przy powrocie.
- Referencje są wersjonowane: nowy zestaw `.data/native/reference-stage6-nrdcopy-v1`
  (`tools/native/make_nrd_reference.sh`, kontrola `tools/diag/check_nrd_reference.py`). Wszystkie
  wcześniejsze zestawy zostały bez zmian.
  - Zestaw jest statystyczny: nrd_native daje 1 obraz na 20 przebiegów.
  - Minimalny PSNR między przebiegami: orbita 78,2 dB, dlsssr_nrd 75,2 dB, tue 87,8 dB.
- Regresja offscreen z `s6a` i `s6c`: scenariusze bez NRD zgodne bit w bit z
  `reference-stage5-nofma-v1`, walidacja bez błędów. Konfiguracje z NRD sprawdza
  `check_nrd_reference.py` względem nowego zestawu statystycznego (§9).
- Materiały upstream zaktualizowano:
  - `issue-20` i łatka `0015` opisują stan „domyślnie włączone”;
  - łatka nakłada się na `0c86b585` (`git apply --check`).

## 2. NRC: tłumienie samouczenia (§2)

Przemiatanie `tools/diag/nrc_selfatt_sweep.sh`:

- warunki: 1280×720, 240 klatek, stały czas klatki 16,667 ms, stałe ziarna, 3 powtórzenia na
  wartość, preset Custom;
- referencje path tracingu z 4 i 15 odbiciami, liczone w tym samym przebiegu i tym samym
  kodowaniem (różnica między nimi 56–59 dB).

| Scena | att 0,0–0,8 | att 0,75 | att 0,9 | att 1,0 | IS (4 odb.) |
|---|---|---|---|---|---|
| interior, `s6c` | 29,5–37,9 dB (rośnie z att) | 37,03 dB, bias −1,0 | **38,39 dB** | 38,19 dB, bias +0,33 | 37,12 dB |
| interior, `s6e` | – | 37,40 dB, bias −0,84 | **38,49 dB**, bias −0,18 | 38,04 dB, bias +0,50 | 37,12 dB |
| default, manylights | płasko (±0,1 dB) | | | | |

- W etapie 5 (preset Auto) najlepsze było 0,7–0,75: 38,3 dB, a 1,0 dawało 34,8 dB. Optimum
  zależy więc od pozostałych ustawień NRC, które ustawia preset.
- Przy ustawieniach Custom wartość 0,75 jest gorsza od 1,0 o ok. 1 dB w scenie interior.
- **Decyzja:** domyślna wartość zostaje 1,0 (jak w oryginale NVIDIA). Kandydata 0,75 nie
  przyjęto, bo jego przewaga zależy od presetu.
- Adaptacyjne tłumienie (51611eed): mnożnik 0,5 po resecie sieci i po skoku straty, potem
  powrót do 1 przez 25 klatek. Wynik w scenie interior był gorszy przy każdej wartości:
  - att 1,0: 37,86 wobec 38,04 dB, bias −0,62 wobec +0,50;
  - att 0,9: 36,41 wobec 38,49 dB;
  - att 0,75: 34,90 wobec 37,40 dB.
- W scenie default adaptacja była neutralna. Kod wycofano (5ca9534b). Tłumienie zależne od
  błędu predykcji wymagałoby innego sygnału niż strata treningu; nie badano tego.

## 3. NRC na rdzeniach Tensor (§3)

**Wykrywanie i Vulkan.** DXVK na Linuksie włącza `VK_KHR_cooperative_matrix` oraz
`vulkanMemoryModel` i `vulkanMemoryModelDeviceScope`, gdy urządzenie je obsługuje (3f2fff84).

- Backend NRC sprawdza konfigurację 16×16×16 fp16×fp16+fp32 w zakresie subgrupy.
- Wybór backendu: `RTX_NRC_LINUX_BACKEND=fp32|tensor|auto`. Domyślne `auto` wybiera rdzenie
  Tensor, gdy są dostępne.
- Gdy tworzenie pipeline'ów się nie powiedzie, backend wraca do FP32. FP32 zostaje
  referencją i fallbackiem.

**Implementacja.**

- Inferencja (`nrc_linux_infer_cm.comp`) i trening (`nrc_linux_train_cm.comp`) używają
  macierzy kooperacyjnych.
- Wagi są w fp16: kopia surowa i kopia EMA (`nrc_linux_pack.comp`, wykonywane po każdym
  kroku Adama). Akumulacja jest w fp32.
- Delty w treningu są w fp16 bez skalowania. Skala gradientu 1/(batch·3) jest stosowana
  w fp32, więc małe gradienty nie znikają w fp16.
- Adam i wagi główne zostają w fp32.

**Analiza precyzji mieszanej.**

- `nrc_linux_test` (9 scenariuszy, walidacja bez błędów): błąd po treningu jest taki sam jak
  w FP32 (direct 0,0078–0,0083, indirect 0,0095–0,0101).
- Badanie scen (§3.2): jakość TC ≈ FP32. Różnica PSNR jest poniżej rozrzutu między
  przebiegami, z wyjątkiem bounces8: TC 43,80 dB, FP32 42,96 dB.
- Ryzyko fp16 dotyczy aktywacji powyżej 65504. Wejścia kodowania są obcinane do ±60000,
  a radiancja jest skalowana przez `maxExpectedAverageRadianceValue`.

**Redukcja gradientów zamiast atomików** (754455b7, wycofane w 9a9efbf0). Pomiar A/B
w `nrc_linux_test`, 3 przebiegi, mediany (`.data/diag/nrc-ab-reduce-atomics-20261218`):

- redukcja kosztuje 0,05–0,11 ms na klatkę więcej (direct 0,59 → 0,64 ms, 720p
  1,38 → 1,48 ms, self_training 0,63 → 0,73 ms);
- jakość jest ta sama;
- determinizmu też nie daje, bo gradienty siatki haszującej nadal sumują atomiki.

Wrócono więc do atomików.

**Adaptacyjne iteracje treningu** (54204fc1, opcja `RTX_NRC_LINUX_ADAPTIVE_ITERATIONS=1`,
domyślnie wyłączona). Trening trwa 0,21 zamiast 0,68 ms, ale błąd jest 3× większy (0,0247
zamiast 0,0078). Opcja zostaje do dalszych badań. Nie włączono jej, bo pogarsza jakość.

### 3.1. Czasy GPU (nrc_linux_test, sam NRC)

| Rozdzielczość | FP32 | Tensor Core |
|---|---|---|
| 1280×720 | 2,50 ms | 1,38 ms |
| 1920×1080 | 4,24 ms | 2,15 ms |
| 3840×2160 | 14,18 ms | 6,70 ms |

### 3.2. Badanie scen (`tools/diag/nrc_backend_study.sh`, binarka `s6c`, preset Custom)

Scena interior, mediany 240 klatek. Koszt NRC zmierzono znacznikami czasu GPU.

| Rozdz. | Integrator | Klatka | p95 | VRAM | NRC razem | inferencja | trening | Adam |
|---|---|---|---|---|---|---|---|---|
| 720p | IS | 2,51 | 2,58 | 1255 | – | – | – | – |
| 720p | ReSTIR GI | 2,68 | 2,79 | 1607 | – | – | – | – |
| 720p | SHaRC | 2,68 | 2,88 | 1635 | – | – | – | – |
| 720p | NRC FP32 | 4,34 | 4,55 | 1405 | 1,88 | 0,48 | 1,07 | 0,31 |
| 720p | NRC TC | 4,01 | 4,90 | 1405 | 1,56 | 0,24 | 0,97 | 0,33 |
| 1080p | IS | 3,89 | 3,98 | 1686 | – | – | – | – |
| 1080p | ReSTIR GI | 4,29 | 4,42 | 2038 | – | – | – | – |
| 1080p | SHaRC | 4,06 | 4,26 | 2066 | – | – | – | – |
| 1080p | NRC FP32 | 6,22 | 6,40 | 1836 | 2,44 | 1,00 | 1,10 | 0,31 |
| 1080p | NRC TC | 5,66 | 5,91 | 1836 | 1,79 | 0,50 | 0,94 | 0,33 |
| 1440p | IS | 4,95 | 5,12 | 2167 | – | – | – | – |
| 1440p | ReSTIR GI | 5,54 | 5,97 | 2199 | – | – | – | – |
| 1440p | SHaRC | 5,03 | 5,18 | 2201 | – | – | – | – |
| 1440p | NRC FP32 | 7,80 | 8,18 | 2317 | 2,86 | 1,33 | 1,19 | 0,31 |
| 1440p | NRC TC | 6,92 | 7,25 | 2317 | 2,02 | 0,65 | 1,02 | 0,33 |
| 4K | IS | 7,65 | 8,01 | 2693 | – | – | – | – |
| 4K | ReSTIR GI | 8,61 | 8,88 | 3079 | – | – | – | – |
| 4K | SHaRC | 7,75 | 8,04 | 3073 | – | – | – | – |
| 4K | NRC FP32 | 11,12 | 11,39 | 3164 | 3,53 | 2,18 | 1,02 | 0,31 |
| 4K | NRC TC | 9,89 | 10,15 | 3164 | 2,27 | 1,07 | 0,85 | 0,33 |

(czasy w ms, VRAM w MiB procesu renderera)

Jakość: 1920×1080, 240 klatek, referencja ReSTIR w trybie akumulacji z tego samego przebiegu.
Kolumny pokazują PSNR [dB], SSIM i bias, potem PSNR po 30, 120 i 210 klatkach, czyli zbieżność.

| Scena | IS | ReSTIR GI | SHaRC | NRC FP32 | NRC TC |
|---|---|---|---|---|---|
| interior | 40,73 / 0,9892 / −0,88 | **46,36** / 0,9909 / −0,11 | 44,76 / 0,9904 / −0,27 | 44,23 / 0,9903 / +0,32 | 44,13 / 0,9903 / +0,35 |
| zbieżność @30/@120/@210 | 40,3/40,5/40,8 | 44,0/45,9/46,3 | 37,8/42,3/44,4 | 38,2/43,9/44,3 | 37,8/43,9/44,0 |
| bounces8 | 41,02 | **46,70** | 44,67 | 42,96 | 43,80 |
| default | 45,70 | **47,13** | 45,82 | 45,60 | 45,54 |
| manylights | 41,77 | **41,87** | 41,73 | 41,59 | 41,72 |
| dynamic (zmiana w klatce 210) | 45,19 | **46,55** | 45,19 | 45,25 | 45,29 |

- Stabilność czasowa (MAD ostatnich 8 klatek) jest taka sama dla wszystkich integratorów:
  0,32–0,47.
- Wnioski:
  - rdzenie Tensor skracają NRC o 17–36 %, a klatkę o 8–11 % (720p–4K), bez zmiany jakości
    i VRAM;
  - w tych scenach ReSTIR GI daje najlepszą jakość, a NRC jest na poziomie SHaRC lub nieco
    poniżej;
  - NRC zbiega szybciej niż SHaRC (interior @30: 38,2 wobec 37,8 dB, @120: 43,9 wobec
    42,3 dB).

## 4. Audyt integracji SHaRC (§4)

`tools/diag/sharc_audit.sh` z `RTX_DIAG_SHARC_STATS=1` (licznik aktualizacji co 30 klatek,
4b93debd):

- Pamięć podręczna działa:
  - 26,8 tys. rekordów aktualizacji na klatkę w scenie default, 66,8 tys. w interior;
  - wyłączenie aktualizacji albo rozwiązywania (resolve) mocno zmienia obraz (37,8–48,9 dB
    względem pełnej konfiguracji), więc odczyty i predykcja są używane.
- Widoki debugowe SHaRC (610–616) nie nadawały się do oceny trafień. Obraz był w 100 % niezerowy
  i nie dało się z niego odczytać trafień i chybień. Trafienia oceniono pośrednio, przez wyłączanie
  etapów.
- Wcześniejsze „SHaRC ≈ IS” nie było błędem SHaRC. `applyIndirectPreset` przy każdym presecie
  innym niż Custom podmieniał IS na SHaRC, więc obie kolumny były SHaRC.
  - Poprawka: 2f996f55. Szkic upstream: `issue-21` z łatką `0016`.
  - Kolumny „IS” w badaniu NRC etapu 5 i w `nrc_eval` były w rzeczywistości SHaRC. Minimalna
    konfiguracja RTXDI używała presetu Custom, więc tam IS był prawdziwy.

## 5. Wzrost pamięci (§5)

**Właściciel alokacji w runtime.** Tracker LD_PRELOAD ze stosami 48 ramek, 120 cykli, okno
20–120 (`.data/diag/lifecycle-owners-20261218/owners.txt`):

- wzrost wynosi 51,3 MB, czyli 513 kB na cykl;
- 112 % tego wzrostu przypada na jeden stos: `libnvidia-gpucomp` ← `libnvidia-glvkspirv` ←
  eglcore ← `vkCreateRayTracingPipelinesKHR` (`dxvk_raytracing.cpp:363`) ← `compilePipeline`
  ← `DxvkStateCache::compilePipelines` (prewarm).

**Minimalny reproduktor bez renderera.** `tools/native/tests/rt_pipeline_leak_repro.cpp` to
sam Vulkan, bez DXVK i bez kodu Remix.

- Odtwarza 4 pipeline'y RT runtime'u z przechwycenia GFXReconstruct:
  - 12 modułów SPIR-V;
  - układy deskryptorów z flagami wiązań;
  - layouty, etapy i grupy.
- Receptę wyciąga `tools/diag/gfxr_rt_recipe.py`.
- Jeden cykl: urządzenie, kompilacja na 4 wątkach, zniszczenie wszystkiego. Warstwa walidacji
  była załadowana (sprawdzone `VK_LOADER_DEBUG=layer`) i nie zgłosiła komunikatów.

| Wariant | 100 cykli | 300 cykli | 1000 cykli (od cyklu 20) |
|---|---|---|---|
| nowe urządzenie co cykl | +1,9 MB/cykl | +5,4 MB/cykl | **+6,4 MB/cykl**, RSS 332 MB → 6,57 GB |
| jedno urządzenie, pipeline'y od nowa | bez trendu | bez trendu (heap 64 MB) | heap bez trendu (65–350 MB), RSS +0,3 MB/cykl |
| 1 wątek kompilacji | +3,8 MB/cykl | | |
| wspólny `VkPipelineCache` | +5,9 MB/cykl | | |
| deferred host operations | +5,0 MB/cykl | | |

Tracker na reproduktorze (cykle 20–60):

- przybywa 4,7 MB żywych alokacji na cykl;
- 99,7 % z nich powstaje pod `vkCreateRayTracingPipelinesKHR`;
- najgłębsza biblioteka: `libcuda` 41 %, `libnvidia-rtcore` 39 %, `libnvidia-eglcore` 20 %;
- po jednym bloku ok. 250 kB na stos i cykl.

**Klasyfikacja.**

- To wyciek po stronie sterownika w cyklu życia urządzenia: pamięć przydzielona przy kompilacji
  pipeline'ów RT nie wraca po `vkDestroyPipeline` ani `vkDestroyDevice`.
- To nie jest cache z limitem, bo przez 1000 cykli wzrost się nie wypłaszcza.
- To nie jest fragmentacja, bo tracker pokazuje żywe alokacje.
- Przy jednym urządzeniu nie ma wzrostu żywych alokacji. Zostaje tylko wolny wzrost RSS
  (0,3 MB na cykl), co wygląda na fragmentację lub cache alokatora.
- `malloc_trim` tego nie usuwa: to żywe bloki.
- Po stronie aplikacji pomaga tylko unikanie ponownego tworzenia urządzenia, np. przez
  utrzymanie runtime'u przy restarcie renderera w Kicie. Nie wdrożono tego, bo zmienia cykl
  życia HdRemix.
- Raport dla NVIDIA (szkic, niewysłany) ma nową sekcję. Pakiet zawiera reproduktor, receptę,
  wyniki i stosy.

## 6. Awarie sterownika i HdRemix (§6)

**Porównanie ścieżek startu.** `tools/diag/startup_backend_compare.sh` uruchamia warianty
naprzemiennie: przebieg i każdego wariantu przed przebiegiem i+1. Rdzenie są przypisywane
z systemd-coredump.

| Faza | Wtyczka HdRemix | Wariant | Przebiegi | Awarie (SIGSEGV) |
|---|---|---|---|---|
| 1 | etap 5 (16.12) | Kit + HdRemix, `rtx_scene_test` | 15 | 0 |
| 1 | | Kit + Omniverse RTX, ten sam test | 15 | 0 |
| 1 | | Kit + Storm (OpenGL), ten sam test | 15 | 0 |
| 1 | | testy wtyczki HdRemix bez Kitu | 15 | 0 |
| 1 | | start renderera offscreen | 15 | 0 |
| 2 | `s6f` (bieżący kod) | Kit + HdRemix, `remix_features` + `scene_features` | 15 | **2** |
| 2 | | Kit + HdRemix, `rtx_scene_test` | 15 | 0 |
| 2 | | start renderera offscreen | 15 | 0 |
| 3 | `s6f` | Kit + HdRemix, `remix_features` + `scene_features` | 12 | **4** (+1 błąd funkcjonalny, niżej) |
| 3 | | to samo, `dxvk.numCompilerThreads = 1` | 12 | 0 |
| 3 | | to samo, `dxvk.enableStateCache = False` (bez prewarmu) | 12 | 0 |

- Wszystkie 6 rdzeni ma tę samą sygnaturę co awarie z etapu 5: wątek uruchomiony przez sterownik,
  `libnvidia-glcore.so.620.70.10 + 0xe7234b` (w jednym `+0xe7224d`) ← `+0xe428fc` ← `+0xa024d4`,
  bez ramek aplikacji. Awaria następuje przy starcie HdRemix: DXVK właśnie wczytał cache stanów
  i uruchomił 10 wątków kompilatora.
- Awarie występują tylko w testach `remix_features` i `scene_features`. W ich logach są setki
  komunikatów `omni.kit.scene_view.opengl`, czyli w procesie aktywnie działa kontekst OpenGL Kitu.
  `rtx_scene_test` ma jeden taki komunikat i w 30 przebiegach nie zawiódł. W etapie 5 zawiódł
  raz na 4. Samo HdRemix bez Kitu, renderer offscreen i inne backendy Kitu nie zawiodły ani razu.
- Ograniczenie równoległej kompilacji przy starcie usuwa awarie:
  - z jednym wątkiem kompilatora albo bez prewarmu z cache stanów: 0 awarii na 24 przebiegi;
  - bez zmian: 6 na 27 (faza 2 i 3);
  - test dokładny Fishera, jednostronnie: p ≈ 0,016.
  - Zmiana dotyczy dwóch rzeczy naraz, liczby równoległych kompilacji i momentu ich wykonania,
    więc nie wskazuje mechanizmu w sterowniku.
- To pasuje do reproduktora `driver_init_stress`. Zawieszenia (livelock w `libnvidia-gpucomp`)
  wystąpiły tylko w konfiguracjach, które tworzą kontekst OpenGL w czasie kompilacji pipeline'ów
  Vulkan: 2 na 500. Konfiguracje bez OpenGL: 0 na 1000.
- Obejście jest możliwe w konfiguracji DXVK Toolkitu, bez zmian w kodzie, ale ma koszty:
  - jeden wątek wydłuża łączny czas obu testów ze 106 do 157 s;
  - brak prewarmu przenosi kompilację pipeline'ów na moment pierwszego użycia (przycięcia
    w viewporcie).
- Domyślnej konfiguracji nie zmieniono. To decyzja właściciela projektu.
- Raport dla NVIDIA (szkic, niewysłany) ma nową sekcję z tymi liczbami.

**Błąd funkcjonalny w jednym przebiegu.** Faza 3, przebieg 9: `scene_features` zakończył się
kodem 1, bez awarii.
- Zrzut `alpha_cutout.png` nie zawierał nieprzezroczystego czerwonego obszaru: 131 kB, w innych
  przebiegach ok. 600 kB.
- Przebieg trwał 300 s zamiast ok. 106 s.
- Zrzut wygląda na zrobiony, zanim scena była gotowa. Przyczyny nie ustalono. W pozostałych
  przebiegach, które doszły do tego sprawdzenia, błąd się nie powtórzył.

## 7. RTXDI (§7)

- `tools/diag/rtxdi_reservoir_diff.sh` zrzuca bufor rezerwuarów, oświetlenie bezpośrednie i obraz
  końcowy po klatkach 1, 2 (oraz 3, 4). Konfiguracja: Custom, IS, 1 odbicie, bez denoisera,
  640×360.

| Binarka | Reuse | Klatki (zrzut) | Warianty | Przebiegi | Różne bufory |
|---|---|---|---|---|---|
| `s6d` | wył. | 2 (1–2) | 5 | 8 każdy | 0 |
| `s6d` | wł. | 4 (1–4) | 5 | 8 każdy | 0 |
| etap 5 (`fix`) | wł. | 2 (1–2) | 5 | 12 każdy | 0 |
| etap 5 (`fix`) | wł. | 40 (1–2) | minimal | 12 | 0 |
| `s6d` | wł. | 40 (1–2) | minimal | 12 | 0 |

- Warianty: minimal, bez widoczności początkowej, bez best lights, bez jittera, 1 próbka.
- Razem 164 przebiegi, wszystkie identyczne bit w bit. Obejmuje to binarkę z etapu 5, w której
  17.12 zmierzono 7 różnych obrazów na 12.
- Niedeterminizmu nie odtworzono, więc nie da się wskazać przyczyny w kodzie. Skoro ta sama
  binarka i konfiguracja są dziś deterministyczne, różnica leżała w stanie środowiska z 17.12
  (sterownik lub GPU przed restartem). To wniosek z wykluczenia, nie dowód.
  Łatki upstream nie zaproponowano.
- Przegląd shaderów:
  - shadery Slang nie zmieniły się w etapie 6. Skaner `rw_neighbor_read_scan.py` daje
    49 kandydatów; w etapie 5 było ich 50, wszystkie przejrzane ręcznie, a jeden okazał się
    błędem naprawionym łatką 0014;
  - nowe shadery NRC TC (`train_cm`, `infer_cm`, `pack`) przejrzano ręcznie: bariery między
    warstwami, maski i redukcje są na miejscu, wiersze subgrup są rozłączne;
  - `tue_linux_upscale.comp` ma osobne wejścia i wyjścia (historia ping-pong).

## 8. Audyt funkcjonalny Linux – Windows (§8)

Porównanie komponentów RTX Remix (runtime i Toolkit). Stan Linuksa opiera się na kodzie gałęzi
`stage-6` i testach regresji (§9).

| Komponent | Windows | Linux (port) | Status |
|---|---|---|---|
| Path tracer, RTXDI, ReSTIR GI, NEE cache, SHaRC | otwarty kod | ten sam kod, Slang skompilowany natywnie | pełna zgodność; regresja offscreen bit w bit |
| NRD | biblioteka budowana ze źródeł | natywna `libNRD.so` ze źródeł | zgodne; kopia wejść domyślnie (§1) |
| DLSS SR / RR | NGX (zamknięte) | oficjalne biblioteki NGX dla Linuksa 310.9.16 | działa |
| DLSS Frame Generation / MFG | NGX + DLFG | NGX `dlssg` dla Linuksa, prezentacja przez `DxvkDLFGPresenter` | test `dlfg` liczy prezentacje wygenerowanych klatek (Wayland, X11) |
| DLSS-NR | NGX | brak nagłówków i biblioteki w publicznym SDK dla Linuksa | **niedostępne** (komunikat w runtime) |
| NRC | zamknięte `NRC_Vulkan.dll` | niezależna implementacja (FP32 i rdzenie Tensor) | działa; jakość ≈ SHaRC, oryginał NVIDIA niedostępny |
| Reflex | `NvLowLatencyVk.dll` (zamknięte) | `VK_NV_low_latency2` (`rtx_reflex_linux.cpp`) | działa w rendererze okienkowym (statystyki `[Reflex]` w teście `dlfg`); w HdRemix nie ma prezentacji, więc Reflex nie ma czego taktować |
| XeSS | `libxess.dll` (zamknięte, Intel) | slot XeSS obsługuje niezależny upscaler czasowy (`tue_linux`) | inny algorytm; licencja XeSS zabrania odtwarzania |
| RTX IO | `rtxio.dll` (zamknięte) | własna dekompresja GDeflate: `VK_NV_memory_decompression` + CPU | działa (testy RTX IO, 4) |
| Aftermath | `GFSDK_Aftermath_Lib.x64.dll` | tylko biblioteka dostarczona przez użytkownika (`RTX_AFTERMATH_LIB`) | opcjonalne; bez biblioteki: logi i walidacja Vulkan |
| Sentry (raporty awarii) | sentry-native | sentry-native zbudowany natywnie, transport `none` | raporty tylko lokalnie; w kodzie nie ma ścieżki sieciowej |
| OpenXR / OpenVR | oba | OpenXR przez loader (Monado); OpenVR brak | OpenVR **niedostępne** |
| NVAPI (informacje o GPU) | NVAPI | brak NVAPI na Linuksie | **niedostępne**; zamiennik: właściwości Vulkan i `nvidia-smi` |
| Eksport widocznego zbioru, MessageChannel | komunikaty Windows | brak odpowiednika | **niedostępne** (ostrzeżenie w logu) |
| Mostek D3D9 dla gier | `d3d9.dll` w grze (Windows) | poza zakresem portu (gry są aplikacjami Windows) | nie dotyczy |
| Toolkit: Kit 110.1 | Windows | oficjalny Kit SDK dla Linuksa | działa |
| Toolkit: HdRemix | `HdRemix.dll` | `HdRemix.so` (port), delegat Hydra | działa; rzadkie awarie sterownika przy starcie (§6) |
| Toolkit: `usdg`, `RemixCategories` | DLL | natywne `.so` | działa |
| Toolkit: narzędzia tekstur | NVTT (zamknięte) | `rtx_texconv` (natywne) | działa |
| Toolkit: Omniverse RTX, Storm | oba | oba | działa |
| Toolkit: REST, MCP, ComfyUI, PL/EN | | | działa |

Komponenty zamknięte, z których port nadal korzysta: sterownik NVIDIA, biblioteki NGX (DLSS,
oficjalne dla Linuksa) i Kit SDK (oficjalny dla Linuksa). Funkcje bez odpowiednika na Linuksie:
DLSS-NR, OpenVR, NVAPI, eksport widocznego zbioru. Funkcje zastąpione niezależną implementacją:
NRC, XeSS (inny upscaler), RTX IO, Reflex (rozszerzenie Vulkan), narzędzia tekstur. Zabezpieczeń
licencyjnych nie obchodzono: zamknięte biblioteki Windows nie są ładowane ani emulowane.

## 9. Regresja, audyt kodu, eksport (§9)

**Pełna regresja**: `.data/tmp/full-regression-stage6-20261218`. Binarki: `s6f` i nowo zbudowany
`HdRemix.so` (sha256 `741824d9…`). Poprzednia wtyczka z 16.12 jest zachowana w
`.data/diag/stage6-20261218/bin/`. Przed startem: 49 GB wolnego miejsca, sesja graficzna aktywna.

- **22 z 24 kroków PASS.** Wśród nich:
  - offscreen: bit w bit z `reference-stage5-nofma-v1`, walidacja bez błędów;
  - hdremix_plugin, RTX IO (4), aftermath_linux, dlfg, nrc_linux, nrc_eval, upscaler_eval,
    fg_quality, openxr_sim, pipeline_lifetime, toolkit_nrc, nrc_sanitizers, privacy.
- **Testy jednostkowe Toolkitu: 18/18 rozszerzeń.**
- `toolkit`: 13 z 14 testów PASS. `scene_features` zakończył się SIGSEGV przy starcie HdRemix,
  w wątku sterownika `libnvidia-glcore + 0xe7234b` (rdzeń 1452840). To ta sama awaria co w §6.
  Testu nie wyłączono.
- `aftermath_kit`: jeden FAIL. Przy włączonym Aftermath zrzuty po edycji materiału i transformacji
  były identyczne z obrazem wyjściowym. Trzy powtórzenia
  (`.data/tmp/aftermath-kit-retry-20261218`) przeszły 3/3. Traktuję to jako niestabilność
  i opisuję tutaj; testu nie zmieniano.

**Referencje NRD** (`check_nrd_reference.py`, zestaw `reference-stage6-nrdcopy-v1`, po
3 rendery `s6f`):

- nrd_native, dlsssr_nrd i tue: PASS.
- nrd_orbit: **FAIL**, PSNR 75,6–76,2 dB przy limicie 77,17 dB. Binarka `s6a`, z której zrobiono
  referencję, dziś też nie przechodzi: 69,1–76,1 dB (`s6c` 74,4–76,1; `s6d` i `s6e` 2 z 3 PASS).
  - Nie jest to więc zmiana kodu po `s6a`. Rozrzut tej konfiguracji (orbita kamery z NRD) jest
    dziś większy niż w 20 przebiegach referencji z 15:10.
  - Limitu nie obniżono. Zestaw referencji zostaje bez zmian. Kryterium dla nrd_orbit wymaga
    większej próby referencyjnej (do decyzji).
- Pierwszy render nrd_orbit `s6f` zakończył się znaną awarią `libnvidia-eglcore + 0xd5441d` przy
  starcie (rdzeń 1484708). Powtórzono go w osobnym katalogu.

**Audyt kodu.**

- Pełny build: 0 ostrzeżeń kompilatora. Reproduktor pamięci kompiluje się bez ostrzeżeń przy
  `-Wall -Wextra`.
- Zmiany w kodzie wspólnym z Windows:
  - nowe pole `khrCooperativeMatrix` i rozszerzenie opcjonalne;
  - włączenie cech tylko w `#ifndef _WIN32`;
  - wywołanie w `rtx_nrc_context.cpp` w `#ifndef _WIN32`;
  - poprawka presetów `2f996f55` i kopia NRD działają na obu systemach.
  - Na Windows nie kompilowano.
- Opcje diagnostyczne są domyślnie wyłączone: `RTX_DIAG_SHARC_STATS`,
  `RTX_NRC_LINUX_PROFILE`, `RTX_NRC_LINUX_ADAPTIVE_ITERATIONS`.
- Kod wycofanych eksperymentów (redukcja, adaptacyjne tłumienie) usunięto przez `git revert`.
  Historia jest zachowana.
- Ręczny przegląd nowych shaderów NRC TC: §7.

**Eksport i weryfikacja.**

- `tools/port/sources.conf` wskazuje gałąź `stage-6`.
- `export_patches.sh`: dxvk-remix 71 łatek, toolkit-remix 19.
- `git am` na czystych drzewach bazowych daje drzewa identyczne z gałęziami `stage-6`
  (`.data/tmp/am-verify-stage6-20261218/RESULT.txt`).
- Kopia: `backup/20261218-stage6-complete` (bundle trzech repozytoriów z tagami `stage-6-complete`, `SHA256SUMS` sprawdzone, `git bundle verify` OK).

**Stan.** Nic nie zostało opublikowane ani wysłane. Nie było push. AppImage nie przygotowano.
Sterownika i konfiguracji systemu nie zmieniano. Pakiet dla NVIDIA:
`.data/nvidia-report-package-draft-v5` (25 śladów stosu, kontrola prywatności: 0 trafień, archiwum
z sumą SHA-256). Czeka na decyzję.

Decyzje dla właściciela:

1. Czy w konfiguracji DXVK Toolkitu na Linuksie ustawić obejście awarii startu (§6): jeden wątek
   kompilatora albo brak prewarmu.
2. Czy powiększyć próbę referencyjną nrd_orbit.
3. Czy wysłać pakiet do NVIDIA.
