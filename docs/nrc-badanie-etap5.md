# Niezależny NRC (Linux): koszt, jakość i optymalizacje (etap 5, §7)

> **Korekta (etap 6, 18.12).** Kolumny i wnioski oznaczone w tym dokumencie jako „IS” dotyczą
> w rzeczywistości SHaRC. Badanie używało presetu graficznego innego niż Custom, a
> `applyIndirectPreset` podmieniał wtedy Importance Sampled na SHaRC (zachowanie upstream, poprawka
> `2f996f55`, szkic `issue-21`). Ten sam preset nadpisywał też `rtx.pathMaxBounces` z `rtx.conf`.
> Powtórzone badanie z presetem Custom i prawdziwym IS: `docs/etap-6.md` §3.2. Liczby NRC,
> ReSTIR GI i SHaRC z tego dokumentu dotyczą ustawień presetu, a nie ustawień z `rtx.conf`.

Badanie niezależnej implementacji NRC (`rtx_render/rtx_nrc_linux.cpp`, shadery `rtx_render/nrc_linux/`)
w pełnym rendererze Remix, w porównaniu z Importance Sampling (IS), ReSTIR GI i SHaRC. Implementacja
bazowa nie została zmieniona; wszystkie warianty w tym dokumencie są pomiarami albo prototypami poza
runtime.

Sprzęt i oprogramowanie: RTX 5090, sterownik 620.70.10, plik binarny
`.data/diag/stage5c-20261218/bin/remix_offscreen_render.c2`, stała klatka 16,667 ms,
240 klatek. Skrypty: `tools/diag/nrc_scene_study.sh` (+ `nrc_scene_study_metrics.py`),
`tools/diag/nrc_interior_bias.sh`, `tools/native/nrc_mlp_bench.cpp`. Wyniki:
`.data/diag/nrc-scene-study-20261218/`, `.data/diag/nrc-interior-bias-20261218/`,
`.data/diag/nrc-mlp-bench-20261218/`.

## 1. Sceny

| scena | opis |
|---|---|
| default | scena regresji: słońce i niebo, płaszczyzna, kula, sześcian |
| manylights | `OFFSCREEN_SCENE=manylights`: 64 kolorowe światła sferyczne nad podłożem, bez słońca i nieba |
| interior | `OFFSCREEN_SCENE=interior`: zamknięty pokój 16×16×11 m (czerwone ściany), 4 lampy pod sufitem; światło dociera do większości powierzchni po odbiciach |
| bounces8 | interior z `rtx.pathMaxBounces = 8` (domyślnie 4) |
| dynamic | default, geometria przesuwa się w klatce 120 |
| lightswitch | default, zmiana słońca i nieba w klatce 120 |

## 2. Koszt (mediana czasu klatki, ms; NRC: koszt GPU na klatkę z zapytań czasowych)

| rozdz. | scena | IS | ReSTIR GI | NRC | SHaRC | NRC GPU: inferencja / trening / optymalizator |
|---|---|---:|---:|---:|---:|---|
| 720p | default | 3,04 | 2,94 | 3,21 | 2,86 | 0,03 / 0,73 / 0,14 |
| 720p | interior | 3,05 | 2,68 | 4,82 | 3,20 | 0,49 / 1,15 / 0,26 |
| 1080p | default | 4,07 | 4,00 | 4,64 | 4,33 | 0,06 / 0,56 / 0,14 |
| 1080p | manylights | 4,52 | 4,41 | 4,92 | 4,45 | 0,06 / 0,51 / 0,16 |
| 1080p | interior | 5,23 | 5,32 | 8,61 | 5,27 | 1,40 / 1,20 / 0,52 |
| 1440p | interior | 6,40 | 6,71 | 11,33 | 6,47 | 1,87 / 1,26 / 0,26 |
| 2160p | default | 9,38 | 9,46 | 9,86 | 8,99 | 0,12 / 0,61 / 0,14 |
| 2160p | interior | 10,95 | 11,52 | 15,31 | 11,75 | 3,21 / 1,44 / 0,26 |

Pełna tabela (4 sceny × 4 rozdzielczości × 4 tryby): `results.tsv`.

- **Trening** kosztuje stale ok. 0,5–1,4 ms (3–4 iteracje po 16384 rekordy) niezależnie od
  rozdzielczości, bo liczba rekordów treningowych jest skalowana do stałego budżetu.
- **Inferencja** rośnie z liczbą zapytań. W scenach otwartych większość ścieżek ucieka w niebo i
  zapytań jest mało (0,03–0,12 ms). We wnętrzu każda ścieżka kończy się zapytaniem: ok. 0,9 mln
  zapytań przy 1080p i 3,6 mln przy 4K, czyli 1,4 i 3,2 ms.
- Przyrost całej klatki we wnętrzu (+3,4 ms przy 1080p) jest większy niż zmierzony koszt NRC
  (3,1 ms). Reszta to prawdopodobnie ścieżki treningowe w path tracerze (nie zmierzono osobno).

## 3. Jakość względem zbieżnej referencji path tracingu (720p, ostatnia klatka)

Referencja: tryb referencyjny denoisera, 2048 skumulowanych klatek, osobno dla każdej sceny (dla
dynamic i lightswitch stan po zmianie). sRGB 8 bit po mapowaniu tonów.

| scena | IS | ReSTIR GI | NRC | SHaRC |
|---|---|---|---|---|
| default | 45,06 dB | 46,51 dB | 42,48 dB | 45,06 dB |
| manylights | 37,19 | 37,27 | 37,11 | 37,18 |
| interior | 37,31 (bias +0,76) | 38,94 (−0,14) | 33,51 (**+2,21**) | 37,24 |
| bounces8 | 37,19 | 38,94 | 35,55 (+1,37) | 37,23 |
| dynamic | 44,57 | 46,39 | 44,09 | 44,57 |
| lightswitch | 43,48 | 44,19 | 42,03 | 43,48 |

- ReSTIR GI jest najlepszy we wszystkich scenach. NRC jest najgorszy, najbardziej we wnętrzu.
- **SHaRC** daje obraz identyczny z IS w scenie default i prawie identyczny w pozostałych (0,34 %
  pikseli różni się we wnętrzu). Log potwierdza aktywację trybu SHaRC. Nie ustalono, dlaczego jego
  wpływ jest tak mały; porównanie z SHaRC traktujemy jako niekompletne.

### 3.1. Dodatni bias NRC we wnętrzu: samouczenie

`tools/diag/nrc_interior_bias.sh`, interior 720p:

| wariant | PSNR | bias |
|---|---:|---:|
| IS | 37,20 | +0,81 |
| NRC domyślnie | 33,81 | +2,00 |
| NRC 960 klatek | 34,06 | +2,10 |
| NRC bez treningu (`trainCache = False`) | 19,49 | −15,10 |
| `learnIrradiance = False` | 34,09 | +2,19 |
| `boostEmissives = False` | 34,53 | +1,72 |
| `terminationHeuristicThreshold = 0` | 34,06 | +2,09 |
| `proportionUnbiasedToSelfTrain = 1.0` | 34,51 | +1,77 |
| **`selfTrainingAttenuation = 0.5`** | **37,30** | **−0,83** |

Bias nie maleje z liczbą klatek, więc nie jest kwestią zbieżności treningu. Zmienia się z
tłumieniem samouczenia: przy domyślnym `selfTrainingAttenuation = 1.0` (wartość Remix) cache uczy
się na własnych predykcjach z końca ścieżek. W zamkniętym pokoju o wysokim albedo ta pętla
zawyża radiancję; przy 0,5 bias zmienia znak, a PSNR wraca do poziomu IS. To zachowanie metody przy
danym ustawieniu, a nie dowód błędu w kodzie. Wartości domyślnej nie zmieniono, bo nie sprawdzono
wpływu na inne sceny.

### 3.2. Tłumienie samouczenia na pozostałych scenach

`.data/diag/nrc-selfatt-20261218` (720p, 240 klatek; uwaga: te przebiegi nie ustalały
`RTX_FRAME_TIME_DELTA_MS`, więc porównanie z referencją badania jest przybliżone):

| scena | 1,0 (domyślnie) | 0,75 | 0,5 |
|---|---|---|---|
| default | 42,47 dB (bias +0,16) | 42,62 (+0,01) | 42,82 (+0,09) |
| manylights | 37,11 (+0,03) | 37,06 (+0,04) | 37,09 (+0,00) |
| interior | 33,51 (+2,21) | **38,23 (+0,16)** | 37,30 (−0,83) |

Przy 0,75 bias we wnętrzu praktycznie znika, a NRC przewyższa IS (37,31 dB) i zbliża się do ReSTIR
GI (38,94 dB). W pozostałych scenach wynik się nie pogarsza (różnice ≤0,15 dB). Kandydat na nową
wartość domyślną; nie zmieniono jej bez decyzji właściciela (to opcja Remix, wpływa też na ścieżkę
SDK na Windows).

## 4. Adaptacja po zmianie sceny

Klatki pośrednie z `OFFSCREEN_UNORM_TARGET=1` (kodowanie sRGB raz). PSNR względem referencji stanu
po zmianie; zmiana w klatce 120.

| klatka | 116 | 124 | 128 | 136 | 152 | 236 |
|---|---:|---:|---:|---:|---:|---:|
| IS | 21,02 | 38,82 | 39,76 | 40,25 | 40,62 | 41,11 |
| ReSTIR GI | 21,00 | 40,93 | 41,34 | 41,62 | 41,71 | 42,07 |
| NRC | 21,10 | 38,87 | 39,73 | 40,23 | 40,52 | 40,89 |

Po przesunięciu geometrii NRC wraca do jakości IS równie szybko (4 klatki po zmianie: 38,87 vs
38,82 dB). Opóźnienia adaptacji cache nie widać w tej scenie. Zmiana oświetlenia (`lightswitch`)
zmienia obraz za mało, by ocenić adaptację (PSNR przed i po zmianie ≈40,6 dB).

Pierwsza wersja tej tabeli w `quality.txt` badania (ok. 15 dB we wszystkich klatkach pośrednich)
była błędna: klatki pośrednie bez `OFFSCREEN_UNORM_TARGET` są kodowane sRGB dwukrotnie.

## 5. Optymalizacje

### 5.1. Tensor Cores (VK_KHR_cooperative_matrix): prototyp poza runtime

`tools/native/nrc_mlp_bench.cpp`, sieć jak w NRC (64 wejścia, 3 × 64 ReLU, 3 wyjścia), losowe wejścia i
wagi. Wariant bazowy to schemat fp32 z `nrc_linux` (pamięć współdzielona, wątek = neuron). Wariant
prototypowy używa macierzy kooperacyjnych 16×16×16: fp16 na wejściu, akumulacja fp32. Sterownik
620.70.10 obsługuje ten format na RTX 5090.

| próbki | fp32 [ms] | coopmat [ms] | przyspieszenie |
|---:|---:|---:|---:|
| 230 400 | 0,229 | 0,083 | 2,77× |
| 921 600 | 1,122 | 0,404 | 2,78× |
| 2 073 600 | 2,384 | 1,229 | 1,94× |
| 3 686 400 | 4,505 | 1,845 | 2,44× |
| 8 294 400 | 9,836 | 4,543 | 2,17× |

Średnia różnica wyjść: 0,07 % średniej wartości wyjścia (fp16 wag i aktywacji). W prototypie oba
warianty czytają 256 B wejścia na próbkę z pamięci. Przy 3,7 mln próbek to ok. 0,5 ms, które w
runtime zastępuje kodowanie hash grid w tym samym shaderze, więc zysk samej sieci jest raczej
większy. Szacunek dla wnętrza przy 1080p: inferencja 1,4 → ok. 0,6 ms; przy 4K 3,2 → ok. 1,3 ms.

Wdrożenie w runtime wymaga:
- włączenia `VK_KHR_cooperative_matrix`, `shaderFloat16`, `storageBuffer16BitAccess` i
  `vulkanMemoryModel` przy tworzeniu urządzenia DXVK;
- kompilacji shaderów przez glslc (glslang 12 w budowaniu nie zna `GL_KHR_cooperative_matrix`);
- osobnego wariantu shaderów inferencji (a potem treningu) włączanego opcją, przy zachowaniu
  ścieżki fp32 jako referencji i rezerwy;
- sprawdzenia jakości na scenach z §3.

Nie wdrożono w tym etapie.

### 5.2. Iteracje adaptacyjne i asynchroniczny trening

- Liczbę iteracji wyznacza runtime (`calculateNumTrainingIterations`), a implementacja wymusza co
  najmniej 1 (`1a75aa33`). Zmniejszenie liczby iteracji przy stabilnej stracie oszczędziłoby do
  ok. 1 ms we wnętrzu, ale §4 i §3.1 pokazują, że NRC już teraz ustępuje IS jakością; obcinanie
  treningu nie jest uzasadnione przed rozwiązaniem biasu.
- Asynchroniczny trening (osobna kolejka obliczeniowa) ukryłby 0,5–1,4 ms treningu za path tracingiem
  kolejnej klatki, kosztem opóźnienia wag o klatkę. Wymaga synchronizacji z grafem renderowania DXVK.
  Nie zbadano pomiarowo.

### 5.3. Dostęp do pamięci

Optymalizator Adam aktualizuje tylko wpisy hash grid z niezerowym gradientem (jak Instant NGP).
Pozostały koszt (0,14–0,52 ms) to swobodny dostęp do momentów i parametrów. Czyszczenie gradientów
przed każdą iteracją (`vkCmdFillBuffer` 25 MB) mieści się w pomiarze „trening” i jest małe.
Tablice hash grid (12 × 2^18 × 2 × 4 B = 24 MB) mieszczą się w L2 RTX 5090.

## 6. Wnioski

1. NRC ma sens kosztowy tylko w scenach, gdzie ścieżki kończą się zapytaniem (wnętrza). Tam
   inferencja jest głównym kosztem, a Tensor Cores mogą go zmniejszyć ok. 2–2,8×.
2. W obecnych ustawieniach NRC daje we wnętrzu wyraźny dodatni bias z samouczenia (−3,8 dB względem
   IS). `selfTrainingAttenuation = 0.75` go usuwa (38,23 dB) bez pogorszenia pozostałych scen (§3.2);
   zmiana wartości domyślnej czeka na decyzję.
3. ReSTIR GI daje najlepszą jakość we wszystkich badanych scenach przy koszcie zbliżonym do IS
   (różnice −0,4…+1,0 ms).
4. Wynik SHaRC ≈ IS wymaga osobnego wyjaśnienia, zanim porównanie z SHaRC będzie miarodajne.
