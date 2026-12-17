# Różnica obrazu offscreen względem referencji etapu 3

Stan: przyczyna ustalona 17 grudnia 2026. Referencje etapu 3 nie zostały nadpisane.

## Wynik

Różnica (średnio 0,094, maksymalnie 7 na 255) wynika ze zmiany flag kompilacji w commicie
4ec9c13 (16.12, 00:17). Commit zamienił `-mavx2 -mavx512f -mavx512bw -mavx512vl …` na
przenośne `-march=x86-64-v2 -mtune=generic`. Przy flagach AVX-512 GCC domyślnie łączy osobne
mnożenia i dodawania w FMA (`-ffp-contract=fast`), więc obliczenia na CPU (macierze,
transformacje, dane świateł) zaokrąglają się inaczej. Referencje z 15.12 i poranną regresję
z 16.12 wykonano binarkami zbudowanymi jeszcze z flagami AVX-512.

Restart komputera, nowe jądro i stan środowiska nie mają z tym związku. Pierwsza wersja tego
dokumentu (z 16.12) wskazywała restart jako przyczynę. Ta diagnoza była błędna.

## Dowody

| Test | Wynik |
|---|---|
| Te same zamrożone binarki przed restartem i po nim (jądro 6.12.121 → 6.12.122, moduł NVIDII przebudowany przez DKMS) | wszystkie przypadki deterministyczne identyczne co do bitu; 185 z 188 surowych buforów identycznych (różni się tylko `m_reprojectionConfidence`, niedeterministyczny także w obrębie jednego uruchomienia) |
| Kod i skrypty budowania etapu 4, flagi przenośne | 92065adc, inny niż referencja |
| Kod i skrypty etapu 4, flagi sprzed 4ec9c13 | **identyczny z referencją dla main, camera i lighting** |
| Flagi sprzed 4ec9c13 + `-ffp-contract=off` | 92065adc |
| Flagi przenośne + `-ffp-contract=off` | 92065adc |

Szczegóły i skrypty: `.data/diag/build-flag-experiment-20261217`,
`.data/diag/offscreen-reboot-20261217` (migawki systemu, macierz przed restartem i po nim,
porównanie `compare-pre-vs-post.txt`).

## Zmiana w buildzie

`tools/native/native_flags.sh` dodaje `-ffp-contract=off`. Domyślny build x86-64-v2 nie ma
FMA, więc daje ten sam obraz co dotąd. Build z `NATIVE_ARCH=x86-64-v3` lub `native` przestaje
się od niego różnić. Zachowanie zgadza się z domyślnym MSVC (`/fp:precise`, bez łączenia).

## Do decyzji

Obrazy wariantu bez łączenia FMA zapisano osobno jako materiał diagnostyczny:
`.data/diag/offscreen-reboot-20261217/candidate-reference-no-fp-contraction` (z README
i sumami SHA-256). To nie jest zatwierdzona referencja. Dopóki nie zostanie zatwierdzona,
regresja offscreen porównuje z referencją etapu 3 i kończy się FAIL z opisaną przyczyną.
