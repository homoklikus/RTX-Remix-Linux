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

*[uzupełnienie: `tools/diag/reference_quality_check.sh`, `.data/diag/reference-quality-20261217`]*

## 3. Nowy zestaw referencji

*[uzupełnienie po pozytywnej ocenie jakości]*
