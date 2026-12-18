# Audyt determinizmu renderowania (etap 5)

Stan na 17.12.2026. Wszystkie pomiary pochodzą z renderera offscreen (scena testowa, 427×240
wewnętrznie lub 1280×720, stały czas klatki `RTX_FRAME_TIME_DELTA_MS=16.667`). Każda konfiguracja
była renderowana 20 razy, każdy przebieg w nowym procesie. Dane i skrypty:
`.data/diag/rtxdi-fix-20261217/determinism` (`tools/diag/rtxdi_fix_determinism.sh`,
`tools/diag/determinism_spread.py`) oraz `.data/diag/rw-neighbor-scan.txt`
(`tools/diag/rw_neighbor_read_scan.py`).

## 1. Zasada

Nie wymagamy identyczności bitowej tam, gdzie algorytm z założenia używa operacji
niedeterministycznych (atomiki zmiennoprzecinkowe, wynik zależny od kolejności wątków GPU).
Każdy taki przypadek ma tu opisaną przyczynę i kryterium regresji. Kryterium statystyczne
porównuje rozrzut 20 przebiegów z rozrzutem zmierzonym w tym dokumencie. Nie wolno go
poluzować tylko po to, żeby test przeszedł.

## 2. Wyniki 20 przebiegów (przed poprawką RTXDI → po poprawce `b63add38`)

| Konfiguracja | Różne obrazy | Piksele zmienne [%] | px_std | Ocena |
|---|---|---|---|---|
| Ray Reconstruction (statycznie i orbita) | 1 → 1 | 0 → 0 | 0 → 0 | deterministyczna, kryterium bitowe |
| bez denoisera | 2 → 2 | 0,001 → 0,001 | ≈0 | prawie deterministyczna (3 piksele, 1/255) – przyczyna w §3.2 |
| NRD natywnie / DI 1:4 / DI równe / ReSTIR GI | 20 → 20 | ≈0,27 → ≈0,26 | 0,0003 | NRD specular – §3.1 |
| NRD orbita | 20 → 20 | **8,206 → 1,703** | **0,0108 → 0,0021** | poprawka RTXDI usunęła większość rozrzutu |
| DLSS SR + NRD | 20 → 20 | 3,68 → 3,77 | 0,0050 → 0,0051 | bez zmian (w granicach rozrzutu) |
| TAA-U | 20 → 20 | 0,137 → 0,033 | 0,0001 | NRD |
| TUE (niezależny upscaler) | 20 → 20 | 0,763 → 1,326 | 0,0008 → 0,0017 | NRD; wzrost nie został wyjaśniony, zob. §4 |
| NRC (niezależny) | 20 → 20 | 60,4 → 60,5 | 0,123 → 0,124 | atomiki w treningu – §3.3 |

Obraz uśredniony po 20 przebiegach: dla RR jest identyczny przed i po poprawce; dla NRD statycznie
różnica wynosi ok. 97 dB PSNR. Poprawka nie zmienia więc wyniku średnio, tylko usuwa jego zależność
od kolejności wątków. Bufor `m_reprojectionConfidence` jest po poprawce identyczny bitowo we
wszystkich przebiegach.

## 3. Przypadki niedeterministyczne

### 3.1. NRD: osobne instancje direct/indirect, tylko ścieżka specular

- **Objaw.** Zmienny jest tylko widok debugowy 121 (specular). Widoki 100, 101, 105, 113, 120,
  13, 17 i 36 są deterministyczne. Dotyczy RELAX i REBLUR.
- **Zależność od trybu.** Przy `DXVK_DENOISE_DIRECT_AND_INDIRECT_LIGHTING_SEPARATELY=0` (jedna
  instancja NRD) wynik jest deterministyczny.
- **Wykluczone przyczyny.** Wejście `ReprojectionConfidence` z RTXDI. Współdzielenie zasobów
  tymczasowych (zmiana na prywatne: bez efektu). Niezainicjalizowane tekstury NRD (czyszczenie:
  bez efektu). Bariery, bufory stałych i zestawy deskryptorów w `rtx_nrd_context.cpp`
  (przegląd kodu).
- **Przyczyna (18.12, potwierdzona).** Wyścig danych po stronie Remix, nie błąd biblioteki NRD.
  Remix odszumia „w miejscu”: `IN_DIFF/SPEC_RADIANCE_HITDIST` i `OUT_DIFF/SPEC_RADIANCE_HITDIST`
  to ten sam obraz. Diagnostyka `RTX_DIAG_NRD_ALIAS_LOG=1` pokazała, że dispatch
  „RELAX_DiffuseSpecular - Pre-pass” czyta typ zasobu 7/8 i zapisuje 19/20 tego samego obrazu.
  Pre-pass z promieniem rozmycia > 0 czyta sąsiednie teksele, które inne wątki tego samego
  dispatchu już nadpisały, więc wynik zależy od kolejności wątków GPU. Instancja direct ma
  `diffusePrepassBlurRadius = 0` i niezerowy promień specular, dlatego zmienna jest tylko ścieżka
  specular. Pre-pass NRD nie jest napisany pod wspólny obraz wejścia i wyjścia, a Remix taki podaje.
- **Poprawka.** `RTX_NRD_COPY_INPUT=1` (dxvk-remix `b799b01a`, `3167a2d8`): przed dispatchami NRD
  wejście, które jest tym samym obrazem co wyjście, kopiuje się do osobnego obrazu
  (`m_inputCopy`), a NRD czyta kopię. Pierwsza wersja kopiowała przed `prepareResources()`,
  które przy zmianie rozdzielczości niszczy zasoby (także kopię): segfault w
  `updateAdaptiveScaling` w każdej konfiguracji z NRD. Naprawione w `3167a2d8`.
- **Wynik (20 przebiegów, 640×360, 40 klatek, `.data/diag/nrd-inplace2-20261218`):**

  | konfiguracja | różne obrazy bez → z kopią | px_varying% | PSNR vs PT (2048 klatek) |
  |---|---|---|---|
  | NRD natywnie | 20 → 3 | 0,262 → 0,002 | 35,07 → 35,33 dB |
  | NRD + orbita | 20 → 20 | 2,744 → 1,706 | — |
  | DLSS-SR + NRD | 20 → 19 | 3,440 → 2,746 | 35,98 → 36,49 dB |
  | TUE | 20 → 20 | 0,111 → 0,085 | 35,71 → 35,87 dB |

  Koszt: mediana klatki 1920×1080 (NRD natywnie) 4,35–4,43 ms bez kopii i 4,21–4,57 ms z kopią,
  czyli w granicach szumu. Pozostały rozrzut w konfiguracjach z ruchem kamery i DLSS ma inne
  źródła (§3.2 RTXDI, NRC/ReSTIR, DLSS), których kopia nie usuwa.
- **Stan.** Opcja jest domyślnie wyłączona, bo włączenie zmienia obraz konfiguracji z NRD (lepiej,
  bliżej referencji PT). Włączenie domyślne wymaga decyzji właściciela i nowego, wersjonowanego
  zestawu referencji dla testów z NRD. Szkic zgłoszenia upstream: `docs/upstream-contributions/`.
- **Kryterium regresji.** px_varying% ≤ 0,5 % i px_std ≤ 0,001 dla statycznych konfiguracji NRD
  (zmierzono 0,25–0,28 % i 0,0003). Dla orbity NRD: px_varying% ≤ 3 %, px_std ≤ 0,004
  (zmierzono 1,70 % i 0,0021).

### 3.2. RTXDI: początkowe próbkowanie lub cieniowanie (konfiguracja minimalna)

- **Konfiguracja.** 1 odbicie, importance sampling, bez denoisera, klatka 2.
- **Wynik.** 7 różnych obrazów z 12 po poprawce (9 z 12 przed nią). W klatce 1 direct
  diffuse/specular różnią się krótkimi poziomymi odcinkami (5–8 px, wiersze ok. 158–168).
- **Gdzie występuje.** Znika przy `rtx.useRTXDI=False`. Pozostaje mimo wyłączenia: reuse
  czasowego, reuse przestrzennego, obu naraz, best lights, NEE cache, rzadkiego renderowania
  i ASLR.
- **Przyczyna.** Nieustalona; leży w łańcuchu początkowego próbkowania RTXDI lub cieniowania
  bezpośredniego. W pełnej konfiguracji bez denoisera zostają 3 piksele (1/255).
- **Kryterium.** W konfiguracji „bez denoisera” co najwyżej 2 różne obrazy na 20 przebiegów
  i px_varying% ≤ 0,01 %.

### 3.3. NRC (niezależna implementacja Linux)

- **Przyczyna.** Trening sumuje gradienty atomikami zmiennoprzecinkowymi, więc kolejność
  dodawania zależy od harmonogramu GPU. Wynika to z konstrukcji algorytmu.
- **Kryterium.** Porównujemy jakość, a nie bity: mediana PSNR względem zbieżnej referencji path
  tracingu nie gorsza o więcej niż 0,5 dB od wartości zatwierdzonej. Rozrzut PSNR (odchylenie
  standardowe) z 10 przebiegów ≤ 0,3 dB (§4 i raport NRC).

## 4. Lista kontrolna audytu

| Obszar | Wynik |
|---|---|
| Niezainicjalizowane bufory | Bufory RTXDI i ReSTIR GI są czyszczone przy tworzeniu (`createImageResource` z clear). Czyszczenie tekstur NRD nie zmieniło wyniku. Nowy bufor `m_reprojectionConfidencePrevious` jest czyszczony. |
| Hazardy RW (odczyt sąsiada w tym samym dispatchu) | Skaner `rw_neighbor_read_scan.py`: 50 kandydatów przejrzanych ręcznie. Potwierdzony jeden błąd: `ReprojectionConfidence` (patch 0014). Reservoiry RTXDI i ReSTIR GI, gradienty filtrów: ping-pong, poprawnie. `GBufferLast`, `SelectionGuide`: poprawnie. `BSDFFactor` i `TemporalPosition`: dostęp tylko do własnego piksela. |
| Kolejność dispatchy i bariery | Kolejność jest stała (jeden wątek nagrywania). Przegląd barier w RTXDI, NRD i NRC nie wykazał braków. Walidacja synchronizacji Khronos: 0 błędów w renderze 640×360×40 (etap 4). |
| Atomiki | Całkowitoliczbowe (liczniki, histogram ekspozycji) są deterministyczne co do wyniku. Zmiennoprzecinkowe: trening NRC (§3.3). |
| Inicjalizacja historii czasowej | Każdy przebieg to nowy proces, więc historia startuje pusta. Resety po skoku kamery działają w RR, NRD i ReSTIR GI. |
| RNG | Sekwencje losowe zależą od numeru klatki i piksela. Nie ma źródła losowości zależnego od czasu ani adresu (wynik bez zmian przy wyłączonym ASLR). |
| Rzeczywisty czas klatki | Zależą od niego: długość historii ReSTIR GI, NRD (`timeDeltaBetweenFrames`), RR, czas absolutny w composite i postFx, strumieniowanie tekstur, animacje. `RTX_FRAME_TIME_DELTA_MS` ustala zarówno deltę, jak i czas absolutny, dlatego testy jakości go używają. |
| Precyzja (CPU) | Do 16.12 obraz zależał od flag kompilatora (łączenie FMA, `docs/offscreen-reference-drift-20261216.md`). Teraz `-ffp-contract=off`, więc obraz nie zależy od `NATIVE_ARCH`. |
| Precyzja (shadery) | Natywny Slang generuje inne instrukcje niż fork NVIDIA (np. `NMin`/`NMax` zamiast `FMin`/`FMax`). Analiza w raporcie etapu 5, §8. |
| Wyścigi asynchronicznego ładowania | Testy renderują z synchroniczną kompilacją (`RTX_ENABLE_ASYNC_COMPILATION=0`) i czekają na zakończenie kompilacji shaderów przed pierwszą klatką. Strumieniowanie tekstur nie dotyczy sceny testowej (tekstury proceduralne i jedna tekstura nieba). Nie weryfikowano na scenach z dużą liczbą tekstur. |
