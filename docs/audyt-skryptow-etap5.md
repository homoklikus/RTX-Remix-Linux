# Audyt skryptów testowych i diagnostycznych (etap 5)

Stan: 17.12.2026. Powód: zadania kolejek GPU z 17.12 nie uruchomiły się, bo ścieżki ze spacjami
nie były w cudzysłowach, a pliki zapisane przez most do komputera nie miały prawa wykonania.

## Przyczyny wcześniejszych niepowodzeń

| Problem | Gdzie | Skutek | Poprawka |
|---|---|---|---|
| Ścieżka projektu (`…/RTX Remix linux`) w zmiennej bez cudzysłowów w przekierowaniu (`> $D/x.log`) | jednorazowe skrypty kolejek w `.data/tmp/gpu_queue_{1,2}.sh` (nie w `tools/`) | `ambiguous redirect`; kroki nie wystartowały, a kolejka szła dalej | kolejki 3–8 używają ścieżek względnych od katalogu projektu albo ścieżek w cudzysłowach; `shellcheck` wykrywa ten błąd (SC2086) |
| Pliki zapisane przez most mają uprawnienia 0600 | nowe skrypty w `tools/` | `rc=126`, kolejka kontynuowała pracę | `chmod 755` dla `*.sh` (`23d8081`); każdy nowy skrypt dostaje `chmod` przed commitem |
| Brak zmiennych sesji graficznej w procesie uruchamiającym zadania (po wybudzeniu komputera) | `run_toolkit_nrc_test.sh` | Kit bez okna, SIGSEGV w ImGui, test FAIL bez jasnej przyczyny | `rtx_import_session_env` w `tools/env.sh`; test GUI kończy się teraz komunikatem `FAIL ENV` i kodem 3, gdy nie ma sesji; regresja importuje zmienne na starcie |
| Edycja działającego skryptu bash | `run_upscaler_statistics.sh`, pętla awarii | bash czyta skrypt w trakcie wykonania, więc zmiana w miejscu mogłaby zmienić działający proces | zmiany przez plik tymczasowy i `mv` (nowy i-węzeł, działający proces czyta starą wersję) |

## Przegląd wszystkich skryptów (`shellcheck`, 74 pliki `*.sh`)

- Poziom ostrzeżeń: 21 zgłoszeń, w tym 11 × SC2034 (nieużywane zmienne, nieszkodliwe).
- Błąd poprawiony: kolejność przekierowań `2>&1 >` w `tools/diag/system_snapshot.sh` (stderr nie
  trafiał do pliku).
- Celowe dzielenie na słowa (SC2086/SC2206) zostaje, bo zmienna zawiera listę opcji:
  - `set -- $spec` w `gen_embedded_resources.sh`;
  - `${NATIVE_SANITIZE_FLAGS:-}` w `build_nrc_linux_test.sh`;
  - tabela konfiguracji w `run_driver_init_stress.sh`;
  - `MODES`/`SCENARIOS` w `run_nrc_verification.sh`.
- Prawa wykonania: brak tylko w `tools/env.sh` i `tools/native/native_flags.sh`, które są dołączane
  przez `source` i nie powinny być wykonywalne.
- Pełna lista: `.data/diag/script-audit-20261217/shellcheck-warnings.txt`.

## Katalogi ze spacjami i polskimi znakami

Kopię `tools/` uruchomiono w katalogu `.data/tmp/test ąęłóśżź ścieżka z spacją` na plikach
wejściowych z polskimi znakami i spacjami w nazwach:
- `bash -n` wszystkich 74 skryptów: bez błędów;
- `tools/env.sh` wylicza katalog główny poprawnie;
- `crash_loop_stats.py`, `compare_render_images.py` i `compare_upscaler_statistics.py` działają.

Pełne testy GPU działają w katalogu projektu, który zawiera spacje. Skrypty wyznaczają katalog główny
przez `cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P` i nie zawierają ścieżek bezwzględnych.

## Kody wyjścia, limity czasu, wznawianie, wykrywanie nieuruchomionych testów

| Aspekt | Stan |
|---|---|
| Kody wyjścia | `run_full_regression.sh` zapisuje `rc` każdego kroku. `rc=126/127` (brak pliku lub uprawnień) liczy się jako FAIL, a nie jako pominięcie. |
| Limit czasu | Renderery i testy cyklu życia działają przez `run_with_backtrace.sh`/`timeout`; po przekroczeniu limitu zapisywany jest backtrace i zwracany kod 124. |
| Wznawianie | `run_upscaler_statistics.sh`, `run_nrc_verification.sh` i pętle awarii pomijają przebiegi z gotowym wynikiem. Przebieg zakończony awarią jest zachowany jako `runN.failed-K` i zapisany w `failures.tsv`. |
| Zapis wyników | Każdy test zapisuje do osobnego katalogu (`RTX_TEST_RUN_DIR`); niczego nie nadpisuje i nie usuwa wcześniejszych wyników. |
| Testy, które się nie wykonały | Regresja podaje liczby testów jednostkowych z logów (715). Kroki bez linii „Ran N tests” sprawdzono ręcznie w podsumowaniu Kit (`Count: 1`). |

**Zalecenie:** każda kolejka uruchamia się z `bash -n` i `shellcheck -S warning` przed startem,
a krok, który nie wystartował (`rc` 126/127 lub `ambiguous redirect`), przerywa kolejkę zamiast
przechodzić dalej.
