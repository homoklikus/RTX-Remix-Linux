# Etap 5 – diagnostyka po restarcie, poprawka RTXDI, statystyki, NRC, Slang, awarie

Stan na 17.12.2026, wieczór. Szczegóły surowe: `.data/diag/` (ścieżki podane w sekcjach).
Wszystkie testy jakości używają stałego czasu klatki (`RTX_FRAME_TIME_DELTA_MS=16.667`),
chyba że zaznaczono inaczej.

## 1. Różnica względem referencji etapu 3 (§1)

- Restart, nowe jądro i przebudowany moduł NVIDII **nie zmieniły** wyniku. Zamrożone binarki dały
  przed restartem i po nim identyczne co do bitu obrazy we wszystkich przypadkach deterministycznych.
  Identycznych jest 185 ze 188 surowych buforów; jedynym różniącym się jest bufor wyścigu RTXDI.
- Przyczyna: łączenie FMA przez GCC po zmianie flag w `4ec9c13`. Szczegóły:
  `docs/offscreen-reference-drift-20261216.md`. Poprawka: `-ffp-contract=off` (`4494a02`).
- Weryfikacja pełnej przebudowy z nowymi flagami: obrazy main, camera i lighting są identyczne
  z binarką sprzed zmiany flag (main `92065adc…`, `.data/diag/stage5-diag-20261217/regression-*`).
- Obrazy kandydujące na nową referencję leżą osobno, niezatwierdzone:
  `.data/diag/offscreen-reboot-20261217/candidate-reference-no-fp-contraction/`.

### Nowe znalezisko: podwójne kodowanie sRGB w rendererze testowym

Renderer offscreen zapisuje do obrazu `B8G8R8A8_SRGB`. Runtime sam konwertuje wynik do sRGB
(`dispatchSRGBDither`), więc blit do obrazu sRGB koduje każdą zwykłą klatkę drugi raz. Wyjątkiem
jest klatka, która robi zrzut RTX: tam upstream pomija własną konwersję (obejście TREX-553). Taką
klatką jest ostatnia klatka renderera i tylko ona jest zakodowana poprawnie. Referencje i obrazy
końcowe są więc poprawne. Klatki pośrednie (`OFFSCREEN_SAVE_LAST`) były natomiast rozjaśnione:
średnia 203 zamiast 157 na 255.

Konsekwencje i poprawki:
- Metryka „flicker” w pierwszym przebiegu statystyk upscalera porównywała ostatnią klatkę pośrednią
  z obrazem końcowym, więc mierzyła ten skok jasności (≈43/255), a nie zmianę w czasie.
  Analizę powtórzono na samych klatkach pośrednich (`632fbd9`); stary wynik zachowano jako
  `statistics-v1-flicker-with-final-frame.*`.
- Nowa opcja `OFFSCREEN_UNORM_TARGET=1` (`7edb934`): cel UNORM, jak typowy back buffer D3D9, i brak
  zrzutu w ostatniej klatce. Wszystkie klatki są wtedy kodowane raz. Używa jej weryfikacja NRC.
  Domyślne zachowanie się nie zmienia, więc referencje etapu 3 pozostają ważne.
- Obserwacja dotycząca upstream (niska waga, niezweryfikowana na Windows): w klatce, w której robiony
  jest zrzut ekranu, gra z back bufferem UNORM dostaje obraz liniowy bez konwersji sRGB, czyli
  ciemniejszy przez jedną klatkę.

## 2. Wyścig RTXDI `ReprojectionConfidence` (§2)

- Poprawka `b63add38` (dxvk-remix), patch upstream 0014, szkic issue 19. Błąd jest obecny od
  `98314db1` i nadal w `origin/main 0c86b585`.
- Determinizm (20 przebiegów na konfigurację): bufor `m_reprojectionConfidence` jest identyczny we
  wszystkich przebiegach. Orbita NRD: piksele zmienne 8,21 % → 1,70 %. RR nie zmienia się (już
  wcześniej był deterministyczny). Szczegóły: `docs/determinizm-etap5.md`.
- Statystyki upscalera (10 przebiegów na preset, 1280×720, 160 klatek), przed → po poprawce:

| Reżim | Wynik |
|---|---|
| stały czas, kamera statyczna | mediany PSNR względem referencji identyczne do 0,001 dB; odchylenie standardowe ≤ 0,0012 dB w obu wersjach (wyścig nie ma tu mierzalnego wpływu) |
| stały czas, orbita | odchylenie standardowe PSNR spada o 76–89 % (TUE 0,005–0,006 → 0,001–0,0015 dB; TAA-U 0,0039 → 0,0005; RR 0,0109 → 0,0012, bo zmienny był obraz NRD użyty jako punkt odniesienia) |
| rzeczywisty czas, statycznie | odchylenie standardowe 0,13–0,46 dB, bez stałego kierunku zmiany po poprawce; rozrzut wynika z czasu klatki |

  Wniosek metodologiczny: w testach jakości obowiązuje stały czas klatki; reżim rzeczywistego czasu
  służy tylko do pokazania wpływu czasu. Na kamerze statycznej rozrzut jest pomijalny także przed
  poprawką; wyścig był widoczny tylko przy ruchu.
- Wydajność i VRAM poprawki: dodatkowy obraz R16F w rozdzielczości RTXDI i jedno kopiowanie na
  klatkę. Pomiar kontrolowany (`tools/diag/rtxdi_fix_perf.sh`): 1280×720, 400 klatek (100
  rozgrzewki), binarki przed i po poprawce uruchamiane naprzemiennie, 6 przebiegów na wersję.

  | Konfiguracja | Mediana [ms] przed → po | p95 [ms] przed → po | VRAM szczyt [MiB] |
  |---|---|---|---|
  | NRD (preset domyślny) | 4,849 (sd 0,072) → 4,885 (sd 0,085) | 5,667 → 5,626 | 1769 → 1769 |
  | Ray Reconstruction | 3,586 (sd 0,089) → 3,571 (sd 0,213) | 4,631 → 4,648 | 1663 → 1663 |

  Różnice mieszczą się w rozrzucie pomiaru, więc koszt poprawki jest niemierzalny w tej scenie.
  Dodatkowy obraz zajmuje 1280×720×2 B ≈ 1,8 MB, poniżej rozdzielczości pomiaru `nvidia-smi`.
  Czasy z przebiegu statystyk binarki z poprawką nie są używane, bo pokrywały się z kompilacją.

## 3. Statystyki upscalerów (§4), binarka z poprawką, stały czas, kamera statyczna

| Preset | PSNR vs zbieżny PT [dB] | SSIM | PSNR krawędzi | Artefakty [% px] | Ostrość | Różne obrazy |
|---|---|---|---|---|---|---|
| natywnie (NRD) | 46,13 ± 0,001 | 0,9921 | 37,85 | 0,044 | 0,988 | 10/10 |
| DLSS RR | 42,69 ± 0 | 0,9907 | 34,30 | 0,158 | 1,000 | 1/10 |
| TUE Quality | 39,94 ± 0,0007 | 0,9878 | 31,23 | 0,364 | 0,960 | 10/10 |
| TUE Balanced | 39,02 ± 0,0011 | 0,9866 | 30,34 | 0,456 | 0,952 | 10/10 |
| TAA-U (0,5) | 38,31 ± 0,00001 | 0,9881 | 31,43 | 0,578 | 1,051 | 10/10 |
| TUE Performance | 38,15 ± 0,0004 | 0,9852 | 29,47 | 0,563 | 0,946 | 10/10 |
| TUE Ultra Performance | 36,66 ± 0,0005 | 0,9823 | 28,10 | 0,830 | 0,936 | 10/10 |

Szum referencji (2048 vs 1024 klatek): 51,2 dB, czyli powyżej wszystkich porównywanych wartości.
Czasy klatki (mediana, binarka sprzed poprawki, przebieg bez zakłóceń): natywnie 3,17 ms;
TUE 1,62 / 1,77 / 1,99 / 2,09 ms (UP / P / B / Q); TAA-U 2,02 ms; RR 2,27 ms.

## 4. Niezależny NRC (§5)

Dane: `.data/diag/nrc-verification-20261217` (`tools/tests/run_nrc_verification.sh`, 3 przebiegi na
tryb i scenariusz, 1280×720, 240 klatek, cel UNORM, referencja: path tracing 1024 klatek, szum
referencji 48,4 dB). Wykresy: `convergence_{static,light,geometry}.png`, `nrc_training.png`,
`comparison_*.png`.

**Czy sieć działa (trening, wagi, predykcje):**
- Ślad `RTX_NRC_LINUX_TRACE`: trening działa w każdej klatce zapisanej w śladzie (233 klatki; 16 iteracji
  w klatkach 0–6, potem 1 iteracja na klatkę przy ok. 2 900 rekordach). Wagi zmieniają się przez cały
  przebieg (średnia |ΔW| na 8 klatek: 1,5·10⁻⁴ na starcie, potem 1–2·10⁻⁵). Strata spada z 13 do
  ok. 0,5, z okresowymi skokami do 10–300; to skoki pojedynczych partii rekordów, nie rozbieganie się
  sieci, bo strata wraca do poziomu bazowego w kolejnej klatce.
- Ablacje: wyłączenie treningu (`trainCache=False`) daje 29,7 dB, a wyłączenie użycia predykcji
  (`resolveAddNrcQueriedRadiance=False`) 29,3 dB, przy 43,5 dB z pełnym NRC. Predykcje są więc
  używane w obrazie, a ich jakość zależy od treningu.

**Jakość względem zbieżnego path tracingu (PSNR końcowej klatki, mediana z 3 przebiegów):**

| Tryb | Statycznie | Po zmianie światła | Po przesunięciu geometrii |
|---|---|---|---|
| IS (importance sampling) | 43,18 | 41,22 | 43,47 |
| ReSTIR GI | 43,77 | 41,87 | 43,57 |
| SHaRC | 43,48 | 41,56 | 43,66 |
| NRC (niezależny) | 43,50 ± 0,01 | 41,56 ± 0,07 | 43,69 ± 0,04 |

- Zbieżność: NRC, SHaRC i IS osiągają poziom końcowy po ok. 60–80 klatkach. ReSTIR GI startuje
  niżej (30,8 dB w klatce 10) i dochodzi do najwyższego poziomu po ok. 150 klatkach.
- Adaptacja do zmiany światła (klatka 120): NRC wraca w pobliże poziomu końcowego w ciągu
  10 klatek, tak jak IS i SHaRC; ReSTIR GI potrzebuje 30.
- Zmiana geometrii: wszystkie tryby tracą ok. 5 dB w pierwszej klatce po zmianie. NRC wraca po
  ok. 70 klatkach, IS po 50, ReSTIR GI i SHaRC po 60.
- Rozrzut między przebiegami NRC (≤ 0,07 dB) spełnia kryterium z `docs/determinizm-etap5.md`.

**Wydajność i pamięć:** VRAM procesu (szczyt): IS ≈ 1,84 GB, ReSTIR GI ≈ 1,80 GB, SHaRC ≈ 1,80 GB,
NRC ≈ 2,02 GB (+0,2 GB na sieć i bufory rekordów). Czasy klatki z tego przebiegu **nie są**
miarodajne dla NRC: ślad weryfikacyjny odczytuje parametry sieci co 8 klatek, co trwa ok. 0,5 s
(potwierdzone `OFFSCREEN_BENCHMARK_TRACE`). Stąd mediana 11 ms w scenariuszu geometrii. Pomiar bez
śladu (`.data/diag/nrc-timing-20261217`, 3 przebiegi, mediany): w scenariuszu geometrii IS 3,42 ms,
ReSTIR GI 3,59 ms, SHaRC 3,53 ms, NRC 4,10 ms, czyli NRC kosztuje ok. +0,7 ms (ok. 20 %) przy
1280×720. W scenariuszu statycznym, mierzonym zaraz po uruchomieniu kolejki, czasy były wyższe
i bardziej rozrzucone (IS 4,65 ms; prawdopodobnie zegary GPU jeszcze się nie ustabilizowały), więc
miarodajne są wartości ze scenariusza geometrii. Jakość w tym przebiegu powtórzyła się
(NRC statycznie 43,47 dB).

**Zastrzeżenia:** to jest nasza niezależna implementacja NRC, a nie biblioteka NVIDIA (nie jest
dostępna na Linuksa). Wyniki dotyczą jednej prostej sceny testowej; o przewadze nad SHaRC nie można
wnioskować. NRC poprawia wynik względem IS o ok. 0,3 dB i jest na poziomie SHaRC.

## 5. Natywny Slang (§8)

- SPIR-V: 597 z 657 modułów różni się od wyniku forka NVIDIA (60 identycznych to shadery bazowe
  DXVK). Kodowanie jest inne w całości: SSA z `OpPhi` zamiast zmiennych, deklaracje 8/16-bit
  storage, więcej dekoracji `NonUniform`.
- Różnice semantyczne:
  - `min`/`max` → `NMin`/`NMax` (semantyka NaN z HLSL/DXIL) zamiast `FMin`/`FMax`;
  - porównania zanegowane jako `FUnord*`, co jest równoważne logicznie;
  - mniej konwersji float↔half i mniej wywołań `Exp2`, `Pow`, `Normalize` w integratorze pośrednim.
- Wszystkie 653 moduły przechodzą `spirv-val`. Układ buforów stałych jest identyczny
  (np. `EyeCorrectionArgs`: offsety 0/36, stride 72).
- Lokalizacja w runtime (`tools/diag/slang_shader_locate.sh`): podmieniano po jednym shaderze,
  porównując bit w bit z deterministycznym obrazem referencyjnym:
  - restir_gi: 2 z 86 shaderów zmieniają obraz – `integrate_indirect_miss_neeCache_wboit`
    i `integrate_indirect_neeCache_material_opaque_translucent_closestHit_wboit`;
  - alt_camera_light: te same 2;
  - importance: 2 z 110 – warianty SHaRC update/query tych samych integratorów;
  - wszystkie pozostałe shadery dają obraz identyczny bitowo.
  
  Każda podmiana daje 57–59 dB, maksymalnie 10–15/255, bez przesunięcia średniej jasności.
  Pełny natywny zestaw: 57,2–57,7 dB.
- `NMin`/`NMax` nie jest przyczyną: po przepisaniu tych instrukcji na `FMin`/`FMax` w module
  natywnym obraz jest identyczny jak przed przepisaniem (`tools/diag/spirv_nminmax_to_fminmax.py`,
  `.data/diag/slang-nminmax-20261217`).
- Wniosek: różnica to rozbieżność numeryczna generowanego kodu w integratorze pośrednim (inna
  kolejność i liczba operacji zmiennoprzecinkowych i konwersji half), a nie błąd semantyczny
  ani układu danych. Nie znaleziono błędu, który uzasadniałby poprawkę w kompilatorze natywnym.
  Wine (fork NVIDIA) pozostaje domyślne, bo daje SPIR-V identyczny z Windows. Natywny kompilator
  jest alternatywą z różnicą obrazu rzędu 57 dB.
- Jeden render z tej serii zakończył się awarią startową z sygnaturą sterownika (§6). Ten sam
  wariant w dwóch pozostałych scenach przeszedł, więc nie wiąże się to z podmienionym shaderem.

## 6. Awarie NVIDIA (§6)

- Ta sama sygnatura (`libnvidia-eglcore +0xd5441d`, wątek sterownika): 5 rdzeni dzisiaj, w trzech
  stanach aplikacji:
  - kompilacja potoku RT i compute jednocześnie (239247);
  - jeden potok compute (273460);
  - jeden potok RT (399084);
  - żaden wątek aplikacji w Vulkan, trwa inicjalizacja NGX (303570, 353778).
- Częstość w seriach renderów ≈ 1 % uruchomień.
- Krótkie pętle startowe (320×180, 2 klatki, ok. 2 s na uruchomienie): 0 awarii na 150 w każdej
  konfiguracji (domyślna, szeregowa, tylko ICD NVIDIA). Krótki start nie dochodzi do fazy, w której
  występują awarie.
- Długie pętle (1280×720, 160 klatek, 300 uruchomień na konfigurację): domyślna 1/300 (20:35:47,
  stan inicjalizacji NGX), szeregowa 0/300, tylko ICD NVIDIA 0/300. Przy częstości ok. 1 % różnica
  1/300 wobec 0/300 nie jest istotna statystycznie, więc te pętle ani nie potwierdzają, ani nie
  wykluczają wpływu równoległej kompilacji, NGX czy innych ICD. Do rozstrzygnięcia potrzeba
  rzędu 2 000 uruchomień na konfigurację (ok. 7 h każda).
- Ocena: sygnatura wystąpiła 17.12 łącznie 7 razy, w trzech stanach aplikacji (równoległe
  tworzenie potoków, pojedynczy potok, inicjalizacja NGX bez wywołań Vulkan z aplikacji), w tym
  przy aktywnej walidacji bez żadnego błędu. Wewnętrzny błąd sterownika jest najbardziej
  prawdopodobną przyczyną, ale bez reproduktora poza Remix i bez symboli sterownika nie jest to
  dowód. Szkic zgłoszenia `docs/nvidia-driver-crash-report-en.md` uzupełniono i **nie wysłano**.
- Nowy, szósty kontekst: test cyklu życia z warstwą walidacji Khronos (20:30:45). Cztery wątki
  kompilowały jednocześnie potoki ray tracingu podczas rozgrzewania shaderów, a główny wątek czekał
  w `RtxInitializer::onDestroy`. Warstwa walidacji była aktywna i do chwili awarii **nie zgłosiła
  żadnego błędu** (0 komunikatów `Validation Error`/`VUID`).

## 7. NRD loader i Monado (§7)

- Cykl życia: pełny test (100 cykli z walidacją, aktywne workery, równoległe zamykanie) przechodzi.
  Przyrost RSS 14 MiB, FD 0. Pętla 30 × 20 cykli bez walidacji (stara binarka testów): 0 awarii.
  Powtórka z przebudowaną binarką (30 × 20 cykli bez walidacji): 0 awarii. Przyrost RSS 45–148 MiB
  na 20 cykli, rosnący także między cyklami 9 i 19 (np. +47 MiB). Pełny test z walidacją dał 14 MiB
  na 100 cykli. Pomiar 100 cykli bez walidacji (`.data/diag/lifecycle-rss-20261217`): RSS
  747 → 1001 MB. Przyrost wynosi ok. 80 MB w pierwszych 10 cyklach, a potem utrzymuje się na
  ok. 2 MB na cykl, bez wycieku deskryptorów (fd_delta = 0). Przebieg z walidacją zakończył się
  awarią sterownika w 20. cyklu (§6); do tego czasu RSS wzrósł o 470 MB w 10 cyklach, za co
  odpowiada głównie stan warstwy walidacji.
  **Otwarte:** przyrost ok. 2 MB na cykl bez walidacji nie jest wyjaśniony. LSan w kompilacji
  z sanitizerami (etap 4) zgłaszał tylko wycieki bibliotek zewnętrznych na liście tłumień, więc
  kandydaci to pamięć sterownika lub NGX albo fragmentacja sterty. Zbadanie tego wymaga
  `heaptrack` lub `massif` na 100 cyklach.
- Monado: reproduktor poza RTX Remix (`tools/native/tests/openxr_instance_cycles.cpp`) wykonał
  12 serii po 20 cykli, z kompozytorem głównym i zerowym, bez awarii. Awaria z 16.12 (wątek
  kompozytora w `dispatch_compute` podczas `xrDestroyInstance`) wymaga więc kontekstu naszego
  procesu. Stos wskazuje na kolejność zamykania wewnątrz Monado; przypisanie ma średnią pewność.

## 8. Regresja końcowa (§11)

`tools/tests/run_full_regression.sh` (`.data/tmp/full-regression-stage5-final`, 21:32–22:00): 22
z 24 kroków przeszło, po powtórce w poprawnym środowisku 23 z 24, a 18/18 rozszerzeń Toolkit przeszło testy jednostkowe. Sprawdzono, że testy
faktycznie się wykonały: logi podają liczby testów, łącznie 715 testów jednostkowych, w tym 1 test
w każdym z trzech rozszerzeń bez linii „Ran N tests”.

| Krok | Wynik | Uwagi |
|---|---|---|
| offscreen | FAIL (oczekiwany) | 20/20 renderów identycznych (`92065adc…`), ale inny niż referencja etapu 3 z powodu FMA (§1). Nowa referencja czeka na decyzję użytkownika. Progów nie obniżono. |
| toolkit_nrc | FAIL w regresji (problem środowiska) | Kit nie otworzył okna, bo proces testowy nie miał `DISPLAY`/`WAYLAND_DISPLAY` (usługa uruchamiająca zadania straciła zmienne sesji po wybudzeniu komputera). Kit kończył się błędem w `ImGui::PushStyleColor`. Powtórka ze zmiennymi sesji (`DISPLAY=:1`, `XAUTHORITY`, `WAYLAND_DISPLAY`): **PASS** (`.data/tmp/toolkit-nrc-rerun-session-20261217`). Toolkit aktywował wszystkie trzy integratory (IS, ReSTIR GI, NRC) i wyrenderował viewport HdRemix. Powtórka z samym `DISPLAY=:0`, bez `XAUTHORITY`, nadal kończyła się błędem. |
| pozostałe 22 | PASS | posix, lifecycle, hdremix_plugin, asset_packages, RTX IO (4), aftermath (2), dlfg, toolkit, nrc_linux, nrc_eval, upscaler_eval, privacy, hdremix_hotreload, fg_quality, openxr_sim, stage5_validation, pipeline_lifetime, nrc_sanitizers |

## 9. Zgodność z Windows (zmiany etapu 5)

| Zmiana | Pliki | Windows |
|---|---|---|
| Poprawka RTXDI (`b63add38`) | `rtx_rtxdi_rayquery.cpp`, `rtx_resources.*`, shadery RTXDI | Kod wspólny. Używa tylko istniejących `copyImage` i bindowania. Zmiana dotyczy Windows tak samo jak Linuksa (to błąd upstream). Na Windows nie kompilowano. |
| NRC: ślad i minimalna iteracja (`8819cd1c`, `1a75aa33`) | `rtx_nrc_linux.cpp` | Plik tylko dla Linuksa; brak wpływu. |
| Przełączniki diagnostyczne (`34e573aa`) | `rtx_shader_manager.*` (`#ifndef _WIN32`), `dxvk_pipecache.cpp` | Podmiana shaderów nie jest kompilowana na Windows. `DXVK_DIAG_NO_PIPELINE_CACHE` używa przenośnego `env::getEnvVar` i domyślnie nic nie robi. |
| `-ffp-contract=off` (`4494a02`) | `tools/native/native_flags.sh` | Tylko build linuksowy. MSVC domyślnie (`/fp:precise`) nie łączy operacji. |
| Renderer testowy, skrypty testów i diagnostyki | `tools/` | Narzędzia linuksowe; brak wpływu na Windows. |

## 10. Eksport i kopia

- `tools/port/export_patches.sh`: dxvk-remix 58 patchy, toolkit-remix 19. Każdy zestaw nałożono przez
  `git am` na bazę (`a64c875`, `ffef8af`). Drzewa wynikowe są identyczne z gałęziami `stage-5`
  (`.data/tmp/patch-verify-20261217`).
- Nowa kopia `backup/20261217-2259` (gałęzie root `da1b58a`, dxvk-remix `34e573aa`, toolkit-remix
  `4498197`), z sumami w `SHA256SUMS`: `266c63880817a08a` dxvk-remix-port.bundle; `8cccff6ee098c21d` root.bundle; `e306c5e4d0f6787c` toolkit-remix-port.bundle;Pliki sprawdzono przez `sha256sum -c`
  i `git bundle verify`. Ten opis dodano commitem po utworzeniu kopii, więc sam nie wchodzi
  w jej skład.

## 11. Zamknięcie etapu (18.12)

### 11.1. Regresja końcowa

Pierwszy przebieg (`.data/tmp/full-regression-stage5-final-20261218`) jest nieważny: od kroku
`upscaler_eval` dysk projektu był zapełniony w 100 % (190 MB wolnego). Dziewięć ostatnich kroków
zakończyło się w 0 s z pustymi logami. Po sprzątaniu (`.data/cleanup-20261218/MANIFEST.txt`, zgoda
użytkownika) regresję powtórzono w całości:

`.data/tmp/full-regression-stage5-final2-20261218`: **23 z 24 kroków PASS**, testy jednostkowe
Toolkit **18/18 rozszerzeń** (te same 715 testów co 17.12). Offscreen przechodzi bit w bit z nowym
zestawem referencji `reference-stage5-nofma-v1`.

| Krok | Wynik | Uwagi |
|---|---|---|
| toolkit | FAIL (1 z 14 testów) | `scene_features` (HdRemix) zakończył się SIGSEGV przy starcie renderera, w wątku sterownika: `libnvidia-glcore.so.620.70.10 + 0xe7234b <- +0xe428fc <- +0xa024d4` (wątek uruchomiony przez sterownik, bez ramek aplikacji). Trzykrotne powtórzenie całego zestawu Toolkit: wyniki niżej. Testu nie wyłączono. |
| pozostałe 23 | PASS | posix, lifecycle, offscreen, hdremix_plugin, asset_packages, RTX IO (4), aftermath (2), dlfg, nrc_linux, nrc_eval, upscaler_eval, privacy, hdremix_hotreload, fg_quality, openxr_sim, stage5_validation, pipeline_lifetime, rtxio_project, toolkit_nrc, nrc_sanitizers |

Powtórzenia Toolkit (`.data/tmp/toolkit-scene-retry-20261218`): trzy pełne przebiegi zestawu Toolkit (14 testów). Przebieg 1 i 3: 14/14 PASS. Przebieg 2: `scene_features` i `rtx_remix` SIGSEGV z tą samą sygnaturą glcore `+0xe7234b` (rdzenie 913087, 914661). Łącznie testy uruchamiające HdRemix (`remix_features`, `scene_features`, `rtx_remix`) wykonano 12 razy, 3 zakończyły się tą awarią, zawsze przy starcie renderera i w wątku sterownika. `HdRemix.so` (16.12) i sterownik się nie zmieniły; 17.12 ten sam zestaw przeszedł. Przyczyny po stronie projektu nie znaleziono; awaria trafiła do raportu dla NVIDIA jako kolejna z klasy „wątek sterownika przy starcie”.

### 11.2. Pamięć: 300 cykli z `malloc_trim`

`.data/diag/lifecycle-memory4-20261218`: przebieg doszedł do ok. 250 cykli i zakończył się znaną
awarią sterownika (wątek sterownika, `libnvidia-eglcore.so.620.70.10 + 0xd5441d`, rdzeń 824192).
W cyklach 9–249 pamięć zajęta (in-use) rosła o **3,6 MB na cykl** (łącznie 856 MB), RSS anonimowy
o 3,4 MB na cykl. To więcej niż 0,85 MB na cykl w przebiegu 100 cykli, czyli zatrzymywanie pamięci
przyspiesza z liczbą cykli. Pamięć GPU stała (261–287 MiB). Wcześniejsze przypisanie
(alokacje bibliotek NVIDIA wołane z `DxvkRaytracingPipeline::createPipeline`, średnia pewność) nie
zmienia się; dokładniejszy podział dla długiego przebiegu nie został zmierzony.

### 11.3. Eksport łatek i kopia

- `tools/port/export_patches.sh`: dxvk-remix **62** łatki (`a64c875..stage-5`), toolkit-remix **19**
  (`ffef8af..stage-5`).
- `git am` każdego zestawu na bazę w osobnym worktree: dxvk-remix 62/62, toolkit-remix 19/19,
  drzewa wynikowe **identyczne** z gałęziami `stage-5` (`8855b9af…`, `734dbf42…`). Ostrzeżenia
  `git am` dotyczą końcowych spacji w istniejących plikach upstream, nie błędów nałożenia.
- Kopia `backup/20261218-1440` (pełna historia wszystkich gałęzi; `stage-5`: root `e251d8d`,
  dxvk-remix `3167a2d8`, toolkit-remix `4498197`), `SHA256SUMS`:
  `4caa750e85342f74…` root.bundle, `31074aca0ae86123…` dxvk-remix-port.bundle,
  `38c51257d71cb095…` toolkit-remix-port.bundle. Sprawdzono `sha256sum -c` i `git bundle verify`.
  Ten opis dodano commitem po utworzeniu kopii, więc sam nie wchodzi w jej skład. Poprzednie kopie
  w `backup/` pozostały bez zmian.

### 11.4. Zgodność z Windows (zmiany od 17.12)

| Zmiana | Pliki | Windows |
|---|---|---|
| `malloc_trim` po `vkDestroyDevice` (`1cc637f3`) | `vulkan_loader.cpp` | Całość w `#ifndef _WIN32`; na Windows bez zmian. |
| Diagnostyka aliasów NRD (`c85d8363`) | `rtx_nrd_context.cpp` | Kod wspólny, przenośne `env::getEnvVar`; domyślnie wyłączona. |
| Kopia wejść NRD (`b799b01a`, `3167a2d8`) | `rtx_nrd_context.{h,cpp}` | Kod wspólny (`copyImage`, `createImageResource`), domyślnie wyłączona (`RTX_NRD_COPY_INPUT=1`). Wyścig, który usuwa, istnieje na każdej platformie. Na Windows nie kompilowano. |
| Sceny badania NRC, mikrobenchmark Tensor Cores, skrypty | `tools/` | Narzędzia linuksowe; brak wpływu na Windows. |

### 11.5. Stan otwartych punktów

- Kopia wejść NRD jest gotowa, ale domyślnie wyłączona: włączenie zmienia obraz konfiguracji z NRD
  i wymaga nowego, wersjonowanego zestawu referencji (decyzja użytkownika).
- NRC: `selfTrainingAttenuation = 0.75` usuwa bias we wnętrzu (33,51 → 38,23 dB) bez pogorszenia
  pozostałych scen (`docs/nrc-badanie-etap5.md` §3.2). Wartość domyślna (1,0) bez zmian, do decyzji.
- Awarie sterownika (eglcore `+0xd5441d`, glcore `+0xe7234b`) zawsze w wątkach sterownika; pakiet
  `.data/nvidia-report-package-draft-v3` (niewysłany).
- RTXDI: niedeterminizm początkowego próbkowania w konfiguracji minimalnej, przyczyna nieustalona.
- SHaRC daje wynik ≈ IS w badanych scenach; przyczyna nieustalona.
