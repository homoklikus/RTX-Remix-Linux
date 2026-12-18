# Referencje renderera offscreen – wyjaśnienie różnicy i nowy zestaw (etap 5)

Stan: 17.12.2026.

## 1. Wyjaśnienie pozornej sprzeczności w raportach

Wcześniejsze raporty mówiły:
1. „Przyczyną dryfu obrazu jest zmiana flag kompilatora.”
2. „`-ffp-contract=off` nie zmieniło obrazu.”

Oba zdania są prawdziwe i się nie wykluczają. Różnicę między referencją a bieżącym obrazem powoduje
**obecność instrukcji FMA w kodzie CPU binarki, która wygenerowała referencje**, a nie sama flaga
`-ffp-contract`:

| Binarka | Flagi (odczytane z `DW_AT_producer` w plikach obiektowych) | Instrukcje FMA w binarce (`objdump`) | Obraz main |
|---|---|---|---|
| Referencje etapu 3 (15.12, przed `4ec9c13`) i jej odtworzenie `dxvk-core-s4oldflags` | `-mavx2 -mavx512f -mavx512bw -mavx512vl … -march=x86-64 -O2` (domyślnie `-ffp-contract=fast`) | **1877** (`vfmadd132ss` 826, `vfmadd231ss` 304, …) | `d63b4df0…` = referencja |
| Po `4ec9c13`: `dxvk-core-s4exact` | `-march=x86-64-v2 -mtune=generic -O2` | **0** | `92065adc…` |
| Stare flagi + `-ffp-contract=off`: `dxvk-core-s4oldfpc` | jak w wierszu 1 + `-ffp-contract=off` | **0** | `92065adc…` |
| Bieżący build (etap 5) | `-march=x86-64-v2 -mtune=generic -O2 -ffp-contract=off` | **0** | `92065adc…` |

- `-mavx512f` udostępnia instrukcje FMA w kodowaniu EVEX: skalarne i 512-bitowe, a z
  `-mavx512vl` także wektorowe xmm/ymm. GCC przy domyślnym `-ffp-contract=fast` łączy wtedy
  mnożenie i dodawanie w jedną operację z jednym zaokrągleniem. `gcc -Q --help=target` dla
  pełnego starego zestawu flag pokazuje `-mfma [disabled]`, więc źródłem FMA są wyłącznie
  instrukcje AVX-512.
- Test minimalny (`float f(float a,float b,float c){return a*b+c;}`, `gcc -O2 -S`): z `-mavx512f`
  powstaje `vfmadd`, z `-march=x86-64-v2` nie, a z `-mavx512f -mavx512vl -ffp-contract=off` też nie.
- `-march=x86-64-v2` nie ma FMA, więc kompilator nie może łączyć operacji niezależnie od
  `-ffp-contract`. Dlatego `-ffp-contract=off` **nie zmienia** obrazu bieżącego buildu.
- `-ffp-contract=off` jest zabezpieczeniem na przyszłość: build z `NATIVE_ARCH=x86-64-v3` lub
  `native` (FMA dostępne) dałby inny obraz niż build domyślny. Z tą flagą wszystkie trzy dają ten
  sam obraz, co pokazuje wiersz 3: stare flagi AVX-512 z `-ffp-contract=off` dają `92065adc`.
- Pochodzenie: kod etapu 4 ze starymi flagami odtwarza referencje etapu 3 bit w bit
  (`.data/diag/s4oldflags-regression`, `exact=1`). Zmiana kodu między etapami 4 i 5 nie zmienia
  obrazu main (`92065adc` w obu).
- Wcześniejszy opis „`-ffp-contract=off` nie zmieniło obrazu” był skrótem myślowym: powinien brzmieć
  „nie zmieniło obrazu **bieżącego, bezFMA buildu**; obraz referencyjny różni się, bo powstał
  z FMA”.

## 2. Jakość obrazu (kryterium przyjęcia nowej referencji)

Zbieżny path tracing (tryb referencyjny, 2048 klatek, 640×360) wyrenderowano dla każdego widoku
dwiema binarkami: tą, która zrobiła stare referencje (z FMA), i bieżącą (bez FMA)
(`tools/diag/reference_quality_check.sh`, `.data/diag/reference-quality-20261217`).

| Widok | Stara vs nowa: PSNR / SSIM | Średnia \|d\| / maks. | Piksele zmienione / > 2 | Przesunięcie średniej | PT(stara binarka): stara / nowa ref. | PT(nowa binarka): stara / nowa ref. |
|---|---|---|---|---|---|---|
| main | 58,03 dB / 0,99878 | 0,094 / 7 | 23,0 % / 0,119 % | +0,003 | 42,285 / 42,286 dB | 42,378 / 42,382 dB |
| camera | 57,84 dB / 0,99873 | 0,095 / 21 | 23,4 % / 0,129 % | +0,002 | 43,742 / 43,754 dB | 43,830 / 43,842 dB |
| lighting | 57,18 dB / 0,99859 | 0,109 / 8 | 26,1 % / 0,256 % | −0,007 | 41,003 / 40,998 dB | 40,957 / 40,955 dB |

Względem zbieżnego path tracingu nowe referencje są tak samo dobre jak stare: różnica wynosi od
−0,005 do +0,012 dB, a SSIM różni się najwyżej o 0,00002. Między dwoma zbieżnymi obrazami PT (stara
i nowa binarka) jest 56,5–58,1 dB, czyli tyle samo, co między starą a nową referencją. Różnica wynika
więc z zaokrągleń w obliczeniach CPU, które przenoszą się na cały obraz. Nie ma systematycznego
przesunięcia jasności ani lokalnego defektu: tylko 0,12–0,26 % pikseli różni się o więcej niż 2/255.
Przyczyna jest jednoznacznie potwierdzona (§1), a jakość się nie pogorszyła, więc nowy zestaw
spełnia warunki zatwierdzenia.

## 3. Nowy zestaw referencji

- `.data/native/reference-stage5-nofma-v1/` (utworzony 18.12.2026, `tools/native/make_reference_set.sh`):
  `offscreen-{main,camera,lighting}.png`, `SHA256SUMS`, `CONFIG.txt` (binarka i jej SHA-256, commity,
  kompilator i flagi, liczba instrukcji FMA = 0, GPU, sterownik, VBIOS, jądro, shadery),
  `quality-vs-previous.json`, `README.txt` z różnicami względem poprzedniego zestawu.
- Każdy widok wyrenderowano 20 razy w niezależnych procesach; wszystkie 20 obrazów każdego widoku
  jest identycznych bitowo (main `92065adc…`).
- Stary zestaw `.data/native/reference-stage3/` pozostaje bez zmian. Kopia diagnostyczna
  `candidate-reference-no-fp-contraction` również została zachowana.
- Test: `run_offscreen_regression.sh` porównuje domyślnie z nowym zestawem (osobny commit `a0f6bd8`).
  Stary zestaw można wybrać przez `OFFSCREEN_REF=.data/native/reference-stage3`; pasuje on wyłącznie
  do buildów AVX-512 z łączeniem FMA. Progi testu się nie zmieniły (wymagana identyczność bitowa).

## Sprzątanie 18.12

Drzewa kompilacji `dxvk-core-s4exact`, `dxvk-core-s4oldfpc` i `dxvk-core-s4oldflags` usunięto
(zgoda użytkownika, brak miejsca na dysku). Plik binarny `dxvk-core-s4oldflags` (FMA, źródło
starych referencji) wraz z bibliotekami i `raport.txt` zachowano w
`.data/diag/build-provenance-20261218/dxvk-core-s4oldflags/` (SHA256SUMS). Pozostałe warianty
odtwarza się skryptem `tools/native/build_dxvk_native.sh` z flagami z tabeli powyżej. Lista
usuniętych katalogów: `.data/cleanup-20261218/MANIFEST.txt`.
