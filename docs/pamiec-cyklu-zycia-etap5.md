# Przyrost pamięci w cyklach życia urządzenia (etap 5, §2)

Stan: 18.12.2026, 01:00. Dane: `.data/diag/lifecycle-memory-20261217`, `lifecycle-memory2-20261218`,
`lifecycle-tracker-20261217`, `driver-stress-memory-20261218`. Narzędzia:
`tools/diag/lifecycle_memory.sh` (klasy mapowań z `/proc/self/smaps`, `mallinfo2`, `malloc_trim`,
pamięć GPU procesu z NVML/`nvidia-smi`) oraz `tools/diag/alloc_tracker.cpp`. Ten drugi to tracker
żywych alokacji przez `LD_PRELOAD` ze stosami 12 ramek. Powstał, bo heaptrack i Valgrind nie są
zainstalowane, a systemu nie zmieniamy.

## Wynik

Przyrost RSS „747 → 1001 MB w 100 cyklach” ma trzy składniki:

| Składnik | Wielkość | Rodzaj | Dowód |
|---|---|---|---|
| Wolna pamięć zatrzymana w arenach glibc (fragmentacja) | 140–300 MB na 100 cykli (pierwsze ok. 2–3 MB na cykl) | **nie wyciek**, pamięć zwolniona, ale nie oddana systemowi | `malloc_free_kb` rośnie razem z `rss_anon`; `malloc_trim(0)` oddaje ją natychmiast: RSS 1024 → 729 MB w cyklu 99 (konfiguracja `trim`) |
| Pamięć sterownika przydzielona przy kompilacji potoków ray tracingu i niezwalniana po `vkDestroyPipeline`/`vkDestroyDevice` | **0,3–1,7 MB na cykl** (in-use + mmap; serie 100 cykli: 0,33–1,66, 1000 cykli: 0,92; duży rozrzut między przebiegami), bez wypłaszczenia do 1000 cykli | rzeczywisty przyrost zajętej pamięci w bibliotekach NVIDIA | tracker: 100 % przyrostu między cyklami 20 a 100 (+48,5 MB) ma stosy w `libnvidia-rtcore` (26,9 MB), `libcuda` (9,4 MB) i `libnvidia-eglcore` (9,1 MB), wywołane z `DxvkRaytracingPipeline::createPipeline`; żadna alokacja naszego kodu nie rośnie |
| Pamięć GPU | brak przyrostu | – | VRAM procesu (`nvidia-smi`) wraca do 20–230 MiB po każdym cyklu, bez trendu; mapowania `/dev/nvidia*` stałe |

Wcześniejsza liczba „~2 MB na cykl przydzielonej pamięci” była zawyżona. Uwzględniała tylko
`uordblks`, a w tym samym czasie część bloków przenosiła się z puli mmap (`hblkhd`, malejąca) do aren.
Właściwa miara to suma in-use + mmap; tracker potwierdza ją niezależnie (+48,5 MB tracker wobec
+46 MB mallinfo w tym samym przebiegu).

## Testy izolacyjne (100 cykli, bez walidacji, jeden czynnik na raz)

| Konfiguracja | Przyrost RSS [MB] | Zajęta pamięć (in-use + mmap) na cykl |
|---|---|---|
| bazowa (dwa przebiegi) | 426 / 182 | 1,42 / 0,38 MB |
| bez kontekstu RTX (samo urządzenie) | 386 | 1,66 MB |
| **bez asynchronicznego prewarmingu shaderów** | **14** | **≈ 0** (tracker: +47 kB na 80 cykli) |
| bez OpenXR | 230 | 0,35 MB |
| bez denoisera (NRD) | 387 | 1,29 MB |
| bez VkPipelineCache | 233 | 0,33 MB |
| bez operacji odroczonych | 222 | 0,43 MB |
| jeden wątek kompilatora | 189 | 0,51 MB (ale wolna pamięć aren nie rośnie: −0,14 MB/cykl) |
| z `malloc_trim` po każdych 10 cyklach | 15 (RSS końcowy po trim) | 1,48 MB (zajętej pamięci trim nie zwalnia) |
| z warstwą walidacji | – (awaria sterownika w cyklu ok. 60) | 0,72 MB |
| 300 / 1000 cykli | – (awaria w cyklu ok. 210) / 1273 | 0,38 / 0,92 MB |

Rozrzut między powtórzeniami tej samej konfiguracji jest duży (bazowa: 1,42 i 0,38 MB na cykl), więc różnice poniżej ok. 1 MB na cykl między konfiguracjami nie są rozstrzygające. Rozstrzygający jest tylko wynik bez prewarmingu (≈ 0, potwierdzony trackerem).

- NGX nie jest inicjowany w tym teście (inicjalizacja leniwa przy pierwszej klatce), RTX IO
  i Aftermath są domyślnie wyłączone, a NRC nie powstaje w trybie ReSTIR GI. Te podsystemy nie mają
  więc udziału w przyroście. NVML jest czytany raz na proces (`c35ccb93`). Wyłączenie OpenXR
  i denoisera nie usuwa przyrostu.
- Jedynym czynnikiem, który usuwa przyrost, jest wyłączenie prewarmingu, czyli kompilacji ok. 100
  potoków (w tym kilkunastu dużych potoków ray tracingu) przy każdym urządzeniu.

## Czy to błąd po naszej stronie?

- Warstwa walidacji Khronos nie zgłasza obiektów niezniszczonych przy `vkDestroyDevice` (0 komunikatów
  `VUID`), więc wszystkie potoki, cache i operacje odroczone są niszczone.
- Bez VkPipelineCache i bez operacji odroczonych przyrost jest taki sam, czyli nie trzymają go te obiekty.
- Tracker nie pokazuje rosnących alokacji w kodzie runtime ani testu.
- Minimalny reproduktor (`driver_init_stress`, 40 pętli × 48 małych potoków RT, `STRESS_MEMORY=1`) nie
  pokazuje przyrostu (in-use + mmap bez zmian). Przyrost dotyczy więc dużych potoków Remix (moduły
  SPIR-V po ok. 50 tys. instrukcji), a nie każdego potoku.

Wniosek z obecnych danych: sterownik NVIDIA 620.70.10 zatrzymuje w pamięci procesu ok. 0,3–1,7 MB na
każde utworzenie urządzenia z kompilacją potoków RT Remix. Przypisanie ma **średnią pewność**:
brakuje reproduktora niezależnego od Remix z dużymi shaderami. Następny krok to wczytanie SPIR-V
integratorów Remix do `driver_init_stress`.

## Wpływ i obejście

- Gra tworzy jedno urządzenie, więc praktyczny wpływ jest pomijalny. Toolkit tworzy urządzenie przy
  starcie i rzadko później. Problem jest istotny tylko dla testów cyklu życia i hosta, który tworzy
  urządzenia wielokrotnie.
- Fragmentację aren (największy składnik RSS) można odzyskać przez `malloc_trim(0)` po zamknięciu
  urządzenia. Propozycja (do wdrożenia i zmierzenia w regresji końcowej): wywołanie `malloc_trim(0)`
  na Linuksie na końcu `shutdownNativeRuntime`. Limit testu pamięci (64 MiB na 100 cykli) zostaje
  bez zmian.

## Pomiar po wdrożeniu `malloc_trim` (18.12)

Wdrożono wariant prostszy od propozycji: `DeviceFn::~DeviceFn` (`src/vulkan/vulkan_loader.cpp`)
na Linuksie wywołuje `malloc_trim(0)` zaraz po `vkDestroyDevice` (dxvk-remix 1cc637f3). Pełna
kompilacja 18.12, plik testu `runtime_lifecycle_tests` sha `6c7888d3…`. Wyniki w
`.data/diag/lifecycle-memory3-20261218/`:

| konfiguracja, 100 cykli | RSS na starcie | przyrost RSS | arena wolna na końcu | w użyciu (+mmap) |
|---|---:|---:|---:|---:|
| base przed zmianą (17.12) | 717–762 MB | 182–426 MB | — | — |
| base po zmianie | 511 MB | **73 MB** | 186 MB | +76 MB (0,85 MB/cykl) |
| noprewarm po zmianie | 334 MB | 1,4 MB | 1,5 MB | ≈0 |

- Przyrost RSS spadł 2,5–6× i jest teraz prawie równy pamięci faktycznie zajętej (76 MB), czyli
  zatrzymaniu przez sterownik opisanemu wyżej. To potwierdza podział: fragmentacja aren była
  największym składnikiem, a rzeczywista retencja zostaje bez zmian.
- Arena nadal pokazuje 186 MB wolnej pamięci w ostatniej próbce. Jest ona zbierana co 10 cykli,
  gdy urządzenie istnieje, więc wolne bloki z bieżącego cyklu nie zostały jeszcze oddane.
- Przebieg 300 cykli przerwała po ok. 20 cyklach awaria sterownika o znanej sygnaturze
  `libnvidia-eglcore.so.620.70.10+0xd5441d` podczas kompilacji potoku RT (rdzeń 623933). Pomiar 300
  cykli trzeba powtórzyć.
- Limit testu pamięci (64 MiB na 100 cykli) **nie został zmieniony**. Przy 73 MB (≈70 MiB) wariant
  base z prewarmingiem nadal go przekracza. Przyczyna leży poza kodem projektu (retencja w
  bibliotekach NVIDIA, średnia pewność). Pakiet testów cyklu życia przeszedł (rc=0): jego scenariusz
  100 cykli działa z `RTX_ASYNC_SHADER_PREWARMING=0` (przyrost 1,8 MB), a prewarming sprawdza osobny
  scenariusz active-workers bez limitu RSS.
