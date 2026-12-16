# Różnica obrazu offscreen względem referencji etapu 3 (16–17 grudnia 2026)

## Objaw

`tools/native/run_offscreen_regression.sh` porównuje `offscreen-main.png` dokładnie (exact) z
`.data/native/reference-stage3/offscreen-main.png` (15.12, 13:14). Od wieczora 16.12 wynik to:

    STATS exact=0 mean_abs_diff=0.093563 max_abs_diff=7 pct_pixels_gt10=0.0000

Wynik jest deterministyczny: każde uruchomienie daje ten sam plik (sha256 92065adc…). Pełna
regresja z 16.12 07:58 (kod etapu 4) dawała jeszcze `exact=1`.

## Co wykluczono (każdy wariant dał identyczną różnicę co do cyfry)

| Wariant | Wynik |
|---|---|
| dxvk-remix HEAD etapu 5 (c35ccb9) | różnica |
| dxvk-remix 81e1fed (kod etapu 4), obecne skrypty | różnica |
| HEAD bez `VK_ENABLE_BETA_EXTENSIONS` (`NATIVE_BETA=0`) | różnica |
| 81e1fed bez flagi beta, czyli flagi jak w etapie 4 | różnica |
| 81e1fed bez obiektów sentry/breakpad/libunwind w archiwum | różnica; binarka ma ten sam rozmiar, więc obiekty nie były linkowane |
| HEAD z cofniętym `rtx_ngx_wrapper_linux.cpp` | różnica |
| `__GL_SHADER_DISK_CACHE=0 CUDA_CACHE_DISABLE=1` | różnica |

`git bisect` po dxvk-remix wskazał 67c2747, ale okazało się, że 81e1fed zbudowany dzisiaj
także daje różnicę. Wynik bisekcji był więc fałszywy.

## Wejścia

`strace -e openat` pokazał wszystkie pliki otwierane przez renderer. Żaden plik wejściowy nie
zmienił się po porannej regresji: sceny, tekstury, biblioteki NGX DLSS 310.9.16, libNRD,
biblioteki USD, nagłówki shaderów (`.data/native/dxvk-shaders`, ostatnia zmiana 14.12) oraz
biblioteki systemowe (sprawdzone po ctime). Sterownik to nadal 620.70.10, a biblioteki
przestrzeni użytkownika NVIDII pochodzą z 14.11.

## Zmiana środowiska

O 21:37 komputer został uruchomiony ponownie, a o 21:47 doinstalowano pakiety: nowe jądro
(niezaładowane), shadow, claude-desktop i chatgpt. Kod i flagi z etapu 4 dają teraz inny obraz,
więc przyczyną jest stan systemu albo GPU po restarcie, a nie kod portu. Dokładnego mechanizmu
nie ustalono.

## Decyzja

Referencji nie nadpisano, progu nie zmieniono, a test pozostaje FAIL (§8 instrukcji etapu 5).
Do decyzji użytkownika:

1. Ponowny restart i powtórzenie testu, żeby sprawdzić, czy różnica znika.
2. Przyjęcie nowej referencji jako osobnego pliku, z zachowaniem referencji etapu 3.
