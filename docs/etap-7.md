# Etap 7 – stabilność HdRemix, wyciek sterownika, nrd_orbit, Aftermath, NRC, Slang, audyt

Gałęzie `stage-7` we wszystkich trzech repozytoriach. Punktem wyjścia jest tag `stage-6-complete`,
zabezpieczony kopią `backup/20261218-stage6-complete` (sumy SHA-256 sprawdzone przed startem).
Sprzęt: RTX 5090, sterownik 620.70.10. Testy GPU uruchamiano pod `systemd-inhibit`.
Sterownika ani konfiguracji systemu nie zmieniano. Nic nie zostało opublikowane ani wysłane.

Zamrożone binarki etapu: `.data/diag/stage7-20261218/bin/` (sumy w `SHA256SUMS`).

| Binarka | Stan kodu |
|---|---|
| `s7a` | pierwsza wersja dławika kompilacji (koniec fazy startowej po 5 s) |
| `s7b` | dławik: koniec fazy startowej, gdy kolejka jest pusta przez 2 s po skompilowaniu potoków |
| `HdRemix.so.s7c` | `s7b` + `hdremix_shadercompilationcount()` (eksport dla testów) |
| `s7d`, `HdRemix.so.s7d` | domyślny tryb `startup`, cache tekstur poza `/tmp` z limitem rozmiaru |
| `s7slang` | jak `s7d`, ale shadery skompilowane natywnym Slangiem (bez Wine) |

## 1. Stabilność HdRemix: bezpieczny tryb kompilacji (§1)

**Mechanizm.**

- W DXVK dodałem dławik kompilacji (`DxvkStateCache::setCompileThrottle`, kod wspólny, domyślnie
  wyłączony). Tryby:
  - `startup`: kompiluje jeden wątek, dopóki kolejka startowa nie pozostanie pusta przez 2 s
    (prewarm z pliku cache i potoki zamówione w tym czasie), najwyżej przez 120 s; potem
    wszystkie wątki;
  - `always`: jeden kompilujący wątek przez całą sesję (tryb bezpieczny);
  - `off`: bez ograniczenia.
- Dławik ustawia wyłącznie linuksowy `HdRemix.so`, przed utworzeniem urządzenia, na podstawie
  `RTX_HDREMIX_COMPILE_SAFETY`.
- Toolkit przekazuje ustawienie `/exts/lightspeed.hydra.remix/compileSafety`. Wartość ustawiona
  ręcznie w środowisku ma pierwszeństwo, więc tryb bezpieczny można wybrać bez zmiany kodu.
- Renderer offscreen, renderer okienkowy i Windows nigdy nie włączają dławika. Na Windows
  HdRemix jest zamkniętym `HdRemix.dll`, a kod Toolkitu działa tylko dla `sys.platform != "win32"`.
- Kolejność domyślnych wartości:
  - najpierw `always`, czyli zatwierdzone tymczasowe ograniczenie do jednego wątku;
  - po teście 100 startów `startup` (976a605d, 730d0ac).
- Prewarm pozostaje włączony.

**Test 100 startów Toolkitu** (`tools/diag/startup_backend_compare.sh`, warianty `kit_safety_*`,
`.data/diag/safety-100b-20261218`):

- Każdy przebieg to dwa starty Toolkitu z testami `remix_features` i `scene_features`, czyli
  tymi, w których w etapie 6 występowały awarie.
- `HDREMIX_DEBUG_FRAMES=1` zapisuje czasy klatek.
- Najpierw 15 rund naprzemiennie, potem sam `startup` do 50 przebiegów.

| Tryb | Przebiegi | Starty Toolkitu | Urządzenia Vulkan | Awarie | Błędy funkcjonalne | Czas przebiegu (mediana) | Klatki p95 / p99 / max | > 50 ms / > 100 ms na test (300 klatek) |
|---|---|---|---|---|---|---|---|---|
| `startup` | 50 | 100 | 2450 | 0 | 0 | 197 s | 1,9 / 133,7 / 437,5 ms | 5,5 / 3,2 |
| `always` | 15 | 30 | 735 | 0 | 0 | 185 s | 1,9 / 134,0 / 434,9 ms | 6,4 / 3,7 |
| bez ograniczenia (etap 6, inna wersja testów) | 27 | 54 | – | 6 (SIGSEGV glcore) | 1 | 106 s | – | – |

- Przy tych samych testach i naprzemiennych przebiegach czas trybów `startup` i `always` jest
  taki sam: 186 i 185 s w fazie naprzemiennej. Przycięć jest nieznacznie mniej w `startup`.
- W `startup` dławik zwolnił się przy 458 z 2450 urządzeń (mediana 3,5 s po utworzeniu).
  Pozostałe urządzenia testów żyją krócej niż kompilacja startowa, bo test otwiera nową scenę co
  kilka sekund, a HdRemix tworzy przy tym nowe urządzenie (§2).
- Porównanie z „bez ograniczenia” jest orientacyjne. Testy z etapu 6 nie czekały na kompilację,
  więc czas nie jest porównywalny. Liczba awarii jest porównywalna.
- Przy jednym wątku wolniej kończy się prewarm. Remix nie path trace'uje, dopóki kompiluje
  shadery (§4), więc pierwszy obraz po otwarciu sceny pojawia się później. Testy mierzą to jako
  oczekiwanie przed zrzutem: od 9 do 231 klatek.
- Pierwsza próba tej serii (`safety-100-20261218-test-wait-too-short`): 21 przebiegów, 0 awarii,
  10 błędów funkcjonalnych spowodowanych zbyt krótkim oczekiwaniem w testach (3 klatki po
  kompilacji). Poprawiono testy, nie runtime, i serię powtórzono.

**Wielokrotne otwieranie projektu.** `run_stability_loop.sh`, tryb `startup`, 30 sesji. Każda
sesja: otwarcie projektu, render, przełączenie Storm ↔ HdRemix, zamknięcie i ponowne otwarcie;
co trzecia kończy się w trakcie kompilacji. Wynik: 30 OK, 0 awarii, 0 zawieszeń, średnio 17,6 s
na sesję.


**Powtórna kontrola po zmianie warunków (19.12).** Po przebudowie HdRemix (`s7d`, ta sama logika
dławika) cache stanów DXVK urósł z ok. 9 600 do 23 275 wpisów. Dławik zwalnia się teraz niemal
przy każdym urządzeniu, a nie przy 458 z 2450 jak w serii 100 startów, gdzie większość urządzeń
kończyła życie, zanim kompilacja startowa się skończyła.

- Krótki test (`.data/diag/stage7-20261218/texcache-check`, 3 przebiegi `startup`): 1 awaria
  w `scene_features` (SIGSEGV, `libnvidia-glcore.so +0xe7224d`, ten sam podpis co w etapie 6),
  tuż po zwolnieniu dławika (po 11 s).
- Seria naprzemienna (`.data/diag/safety-recheck-20261219`, `startup_safety_stats.py`):

| Tryb | Przebiegi | Starty Toolkitu | Urządzenia | Awarie | Inne błędy | Czas przebiegu (mediana) | Klatki p95 / p99 | > 50 / > 100 ms na test | Zwolnienie dławika |
|---|---|---|---|---|---|---|---|---|---|
| `startup` | 20 | 40 | 946 | 0 | 1 | 268 s | 2,9 / 131,0 ms | 5,2 / 3,2 | w 888 urządzeniach, mediana 3,8 s |
| `always` | 20 | 40 | 961 | 1 | 0 | 266 s | 2,9 / 132,3 ms | 5,5 / 3,2 | – |

- Awaria w `always` (przebieg 8, `scene_features`): ten sam podpis glcore, podczas inicjalizacji
  nowego urządzenia, przy jednym kompilującym wątku.
- Inny błąd w `startup` (przebieg 17, `scene_features`, rc 1): delegat HdRemix nie zainicjował
  się w ciągu 30 s (w logu brak jakiejkolwiek linii runtime'u), zrzut viewportu przekroczył limit
  czasu. Proces nie uległ awarii; przyczyny nie ustalono (brak zrzutu stosu z chwili zawieszenia).

**Wniosek.**

- Łącznie po zmianie warunków: `startup` 1 awaria na 23 przebiegi, `always` 1 awaria na 20.
  Etap 6 bez ograniczenia: 6 awarii na 27 przebiegów.
- Ograniczenie wątków kompilacji zmniejsza częstość awarii sterownika, ale jej nie usuwa,
  także przy stałym jednym wątku. Wynik 0 awarii w 100 startach nie jest dowodem skutecznego
  obejścia.
- Tryby `startup` i `always` nie różnią się stabilnością ani czasem w tych próbach, więc
  domyślnym trybem pozostaje `startup` (pełna wielowątkowość po inicjalizacji). `always` i `off`
  pozostają do ręcznego wyboru.
- Błąd pozostaje błędem sterownika (A1 w pakiecie dla NVIDIA): reproduktor to test
  `scene_features` w Toolkicie; ryzyko: rzadka awaria Toolkitu przy otwieraniu sceny.

## 2. Wyciek pamięci sterownika i praca wielogodzinna (§2)

**Reproduktor.** `tools/native/tests/rt_pipeline_leak_repro.cpp` (Vulkan bez DXVK i Remix) został
zachowany. Sprawdzenie zgodności ze specyfikacją:

- warstwa walidacji Khronos bez błędów (etap 6);
- poprawka: struktury cech dołączane do `VkDeviceCreateInfo` tylko dla włączonych rozszerzeń;
  wymagane są rozszerzenia AS, RT pipeline, deferred host operations i ray query;
- poprzednia binarka zachowana jako `.data/native/tests/rt_pipeline_leak_repro.stage6`.

**Praca wielogodzinna** (`tools/tests/memory_soak_cycle.py`, `run_memory_soak.sh`, tryb `startup`,
`.data/diag/memory-soak-20261218`, 2 h):

| Faza | Wynik |
|---|---|
| praca w projekcie, 44,5 min | RSS 5872 → 6115 MB, 285 MB/h (druga połowa 290 MB/h, brak plateau); sterta 256 MB/h |
| ponowne otwieranie projektu | 19,6 MB RSS na otwarcie (22 otwarcia) |
| przełączanie projektów | 10,5 MB RSS na przełączenie (14 przełączeń) |
| pamięć GPU procesu | stała, ok. 2830 MiB |
| deskryptory plików, wątki | stałe |

Pamięć nie osiąga plateau.

**Przypisanie wzrostu** (`.data/diag/memory-soak-attrib-20261219`, po 20 min; przyrost sterty od
4. minuty, RSS z całego przebiegu):

| Delegat | Edycje | Sterta | RSS |
|---|---|---|---|
| HdRemix | nie | ok. 275 MB/h | ok. 490 MB/h |
| HdRemix | tak | ok. 250 MB/h | ok. 440 MB/h |
| Storm | tak | ok. 273 MB/h | ok. 615 MB/h |
| Storm | nie | ok. 110 MB/h | ok. 240 MB/h |

- Wzrost występuje także bez HdRemix (Storm z edycjami), więc większość pochodzi z Kit/Toolkitu,
  nie z runtime'u Remix ani ze sterownika.
- Hipoteza (niezweryfikowana): wzrost jest proporcjonalny do liczby przerysowań viewportu.
  HdRemix przerysowuje w każdej klatce, Storm bez edycji prawie wcale.
- Logi są krótkie (ok. 700 linii), więc to nie przyrost logów.
- Wyciek sterownika przy `vkDestroyDevice` odpowiada za część kosztu ponownego otwarcia projektu,
  bo HdRemix tworzy nowe urządzenie Vulkan dla każdego delegata.
- `malloc_trim` nie był używany jako naprawa.

**Obejście w aplikacji: analiza.**

- HdRemix tworzy runtime (i `VkDevice`) w `_Initialize` delegata i niszczy go w destruktorze.
  Jedna sesja testów `kit_features` tworzy ok. 49 urządzeń.
- Najprostsze obejście to pula runtime'u: utrzymywanie jednego urządzenia przez cały proces
  i ponowne użycie przy zmianie projektu. Jest wykonalne bez przebudowy architektury, ale
  wymaga pełnego zerowania stanu sceny i konfiguracji Remix między projektami (ryzyko przenikania
  ustawień `rtx.conf` i zasobów).
- Izolacja w osobnym procesie nie jest uzasadniona: koszt to ok. 20 MB na otwarcie projektu.
- Decyzja w etapie 7: pula nie jest wdrożona. Wyciek sterownika kosztuje ok. 20 MB na otwarcie
  projektu, czyli przy kilkunastu otwarciach na godzinę mniej niż wzrost pamięci samego Kit
  (ok. 110–275 MB/h). Pula usunęłaby mniejszą część problemu kosztem ryzyka przenikania stanu
  między projektami. Opcję opisano jako możliwe obejście; wymaga osobnego testu izolacji stanu.

**Port: cache tekstur w `/tmp`.** Podczas etapu znaleziono błąd portu (kategoria C):
HdRemix zapisywał przekonwertowane tekstury do `/tmp/hdremix_linux_textures` bez limitu
(1,3 GB, 2097 plików). Na tym systemie `/tmp` to tmpfs w RAM, a zapełnienie go przerwało budowę
(ENOSPC). Poprawka (dxvk-remix 3408915a): katalog `HDREMIX_TEXTURE_CACHE_DIR`, domyślnie
`$XDG_CACHE_HOME/hdremix-linux/textures`, przycinany raz na proces do 2048 MB
(`HDREMIX_TEXTURE_CACHE_MAX_MB`). Skrypty projektu ustawiają cache w `.data` (`tools/env.sh`).
Starego katalogu w `/tmp` nie usunięto.

## 3. NRD: konfiguracja nrd_orbit (§3)

**Próba.** `tools/diag/nrd_orbit_reference.sh` wykonał po 120 niezależnych renderów dwiema
binarkami, naprzemiennie:

- `s6a`: zamrożona binarka, z której powstała referencja etapu 6;
- `s6f`: stan końcowy etapu 6.

Warunki każdego renderu:

- 640×360, 40 klatek, orbita kamery 0,5 rad;
- stały czas klatki 16,667 ms, ziarna z numeru klatki, synchroniczna kompilacja;
- preset Custom, ReSTIR GI, NRD w natywnej rozdzielczości;
- zapisywane jest 8 ostatnich klatek;
- przed każdym renderem odczytywana jest temperatura GPU (`nvidia-smi`, tylko odczyt).

Jeden render `s6f` zakończył się znaną awarią startową sterownika (rc 139). Do analizy weszło
239 renderów.

**Metoda** (`tools/diag/nrd_orbit_stats.py`):

- Średnia referencyjna powstaje z 40 renderów `s6a` (przebiegi 1, 4, 7, …). Pozostałe 80
  renderów `s6a` i wszystkie renderów `s6f` porównano z tą średnią, więc żaden render nie jest
  porównywany ze średnią, która go zawiera.
- Dla każdego renderu: PSNR i SSIM ostatniej klatki oraz migotanie, czyli średnia różnica
  klatka-do-klatki residuum względem średniej na 8 ostatnich klatkach.
- Dla każdej binarki: rozrzut pikseli (odchylenie standardowe na piksel).
- Porównanie binarek: test Manna-Whitneya i test Kołmogorowa-Smirnowa.

| Binarka | n | PSNR min / mediana / max | SSIM min / mediana | migotanie (mediana) | rozrzut pikseli | różnych obrazów |
|---|---|---|---|---|---|---|
| `s6a` (wstrzymane) | 80 | 69,52 / 79,33 / 80,04 dB | 0,99996 / 0,99999 | 0,0018 | 0,0027 | 77 |
| `s6f` | 119 | 70,32 / 78,97 / 80,05 dB | 0,99996 / 0,99999 | 0,0019 | 0,0028 | 112 |

- Manna-Whitneya: p = 0,048. Kołmogorowa-Smirnowa: p = 0,074. Mediana `s6f` jest niższa
  o 0,36 dB. Przy progu p < 0,01 nie ma podstaw, by uznać to za zmianę kodu; patrz też niżej
  zależność od stanu GPU.

**Nowe znalezisko: wynik zależy od stanu GPU.** Pierwsze ok. 10 renderów obu binarek startowało
przy 48–54 °C, bo GPU było nagrzane poprzednimi testami. Ich PSNR wyniósł 70–72 dB, a potem
temperatura spadła do 44–47 °C i PSNR do ok. 79 dB.

- Korelacja Spearmana PSNR z temperaturą: −0,44 (`s6a`, p = 4·10⁻⁵) i −0,45 (`s6f`, p = 2·10⁻⁷).
- Tak samo zachowują się obie binarki.
- Wyjaśnia to porażkę etapu 6: kontrola po regresji odbyła się na nagrzanym GPU i nie przeszła
  nawet binarka, z której zrobiono referencję.
- Dawny próg (minimum z 20 renderów minus 1 dB = 77,17 dB) odrzucał 16 % renderów samej
  binarki referencyjnej.
- Że wynik zależy od taktowania lub temperatury, wskazuje na pozostały w ścieżce NRD/RTXDI
  wyścig po stronie GPU, którego wynik zależy od harmonogramu. Mechanizmu nie wskazano.

**Granice regresji.** Nowy zestaw referencji `.data/native/reference-stage7-nrdorbit-v1`
(średnia, `reference.json`, statystyki, `SHA256SUMS`). Zestaw z etapu 6 został bez zmian.

| Kryterium | Granica | Uzasadnienie |
|---|---|---|
| pojedynczy render | PSNR ≥ 69,52 dB i SSIM ≥ 0,99996 | jednostronna nieparametryczna granica tolerancji: ≥ 95 % renderów referencyjnych powyżej, ufność 95 % (statystyka porządkowa 1 z 80); obowiązuje w każdym stanie GPU |
| partia 20 renderów, start przy GPU ≤ 47 °C | mediana PSNR ≥ 78,47 dB | kwantyl 0,1 % mediany z 20, bootstrap 200 000 losowań z 65 renderów referencyjnych startujących przy ≤ 47 °C |
| porównanie wydań | ≥ 30 renderów naprzemiennie z binarką referencyjną, Mann-Whitney p ≥ 0,01 | wykrywa przesunięcie rozkładu |

- Granicę 47 °C wybrano po obejrzeniu danych. Jest jawnie opisana i sprawdzona prospektywnie
  w regresji (§9).
- `tools/diag/run_nrd_orbit_check.sh` czeka (odczyt temperatury, maksymalnie 15 min), aż GPU
  ostygnie do 47 °C, potem renderuje 20 razy i sprawdza oba kryteria.
- `check_nrd_reference.py` obsługuje nowe granice. Stary format zestawu też działa.
- Granic nie obniżono arbitralnie: wynikają z rozkładu próby.

## 4. Aftermath: edycja materiału i transformacji bez zmiany obrazu (§4)

**Odtworzenie.** `tools/diag/aftermath_edit_loop.sh` uruchamia test integracyjny HdRemix
w Toolkicie w wariantach z Aftermath i bez, z `HDREMIX_DEBUG_FRAMES=1`. Opcja wypisuje dla każdej
klatki HdRemix wersję sceny, z której klatka powstała, i liczbę kompilowanych shaderów Remix.

- Pierwszy przebieg po nowej kompilacji HdRemix zawiódł w obu wariantach, także bez Aftermath.
  Wszystkie trzy zrzuty miały ten sam skrót `7d5e2f3b…` (342 313 B), jak w porażce z etapu 6.
- Warunek odtworzono celowo: pusty dyskowy cache shaderów sterownika tylko dla procesu
  (`__GL_SHADER_DISK_CACHE_PATH` w katalogu przebiegu), przy zachowanym cache stanów DXVK.
  - Bez czekania: 1 porażka na 8 przebiegów (przebieg 3 wariantu bez Aftermath).
  - Wariant z pustym także cache stanów DXVK (nie ma czego kompilować przy starcie) przeszedł
    20 razy na 20.

**Przyczyna (log klatek z porażki, `aftermath-edit-drvcold-20261218/plain_drvcold_nowait/run3`).**

- Po edycji materiału wersja sceny rośnie z 8 do 10, po transformacji do 11. Każda klatka
  HdRemix powstaje z bieżącej wersji sceny, więc zmiany USD i dirty flags delegata Hydry docierają
  do runtime'u.
- Przez cały ten czas `compiling 1`: jeden shader Remix jest w kompilacji asynchronicznej.
- Czas renderu klatki wynosi 0,3–0,8 ms zamiast ok. 1,0–1,6 ms w przebiegu poprawnym.
- `rtx_context.cpp` przy `asyncShaderCompilationActive` pomija path tracing, a obraz docelowy
  zostaje taki jak wcześniej. Viewport pokazuje więc poprzednią klatkę, choć edycja dotarła.
  Test robił zrzut po stałych 8 klatkach.
- Aftermath nie jest przyczyną: porażka występuje też bez niego. Spowalnia jedynie kompilację,
  co wydłuża okno.
- Historia czasowa, synchronizacja wątków i prezentacja: obraz GL jest kopiowany z obrazu
  docelowego po semaforze w każdej klatce. Klatki są prezentowane, ale ich treść się nie zmienia,
  bo runtime nie path trace'uje.
- Na Windows zachowanie jest takie samo (to kod wspólny upstream).

**Zmiany.**

- `HdRemix.so` eksportuje `hdremix_shadercompilationcount()`. `HDREMIX_DEBUG_FRAMES` pokazuje
  liczbę kompilacji.
- Testy `hdremix_integration_test.py`, `hdremix_scene_features_test.py` i `hdremix_remix_features_test.py` przed każdym zrzutem
  czekają, aż przez 40 klatek nie będzie kompilacji (maksymalnie 3000 klatek, potem FAIL)
  i wypisują, ile czekały. `HDREMIX_TEST_NO_SHADER_WAIT=1` przywraca dawne zachowanie do diagnozy.
- Z oczekiwaniem przy pustym cache sterownika przeszło 8 przebiegów na 8, w tym 4 z Aftermath.
  Najdłuższe oczekiwanie wyniosło 231 klatek przed pierwszym zrzutem.
- Trzech poprawnych powtórzeń nie uznano za rozwiązanie. Przyczyna jest pokazana w logu klatek,
  a test sprawdza teraz propagację edycji niezależnie od czasu kompilacji.


## 5. NRC w rzeczywistym viewporcie (§5)

Backend rdzeni Tensor, domyślne `selfTrainingAttenuation` = 1,0 i FP32 jako referencja i fallback
pozostały bez zmian. Nieudane optymalizacje adaptacyjne nie zostały przywrócone.

**Test** (`tools/tests/run_nrc_viewport_check.sh`, `nrc_viewport_cycle.py`,
`.data/diag/nrc-viewport-20261219`): Toolkit z projektem, viewport HdRemix, dwa przebiegi:
`auto` (wybór backendu przez runtime) i `RTX_NRC_LINUX_BACKEND=fp32`. Kroki:

1. wybór integratora NRC w ustawieniach, viewport 960×540;
2. zmiana rozdzielczości viewportu na 1920×1080, potem 1280×720;
3. zmiana integratora NRC → ReSTIR GI → NRC;
4. zamknięcie i ponowne otwarcie projektu.

| Backend | rc | Błędy runtime'u | Utworzone konteksty NRC | Zrzuty | Zgłoszony backend |
|---|---|---|---|---|---|
| `auto` | 0 | 0 | 11 | 6/6 | `Tensor Cores` (11 razy) |
| `fp32` | 0 | 0 | 11 | 6/6 | `fp32` (11 razy) |

- Rdzenie Tensor aktywują się w rzeczywistym viewporcie. Kontekst NRC jest odtwarzany przy każdej
  zmianie rozdzielczości, integratora i projektu, bez błędów.
- Zgodność obrazów Tensor Cores – FP32, liczona na jasnych pikselach: 48,5–51,8 dB we wszystkich
  krokach z NRC. Dla porównania ReSTIR GI (bez NRC) między tymi samymi dwoma przebiegami: 43,4 dB.
  Różnica backendów mieści się więc w zmienności między przebiegami.
- PSNR całego obrazu wynosi ok. 23–25 dB, także dla ReSTIR. Powodem jest zmienny w każdej klatce
  dithering ciemnych obszarów (wartości 0–60), a nie NRC. Dlatego test porównuje jasne piksele.
- Pierwsze dwa przebiegi testu ujawniły błędy samego testu: rozdzielczość 960×540 nie była
  stosowana (rozmiar okna nie ustawia rozdzielczości renderu), rozmiar zrzutu odczytywano przed
  zapisem pliku, zła oczekiwana liczba zrzutów i artefakt `grep -c`. Poprawiono test (383d7af),
  nie runtime. Dane obu prób zachowano (`*-try1-test-bugs`, `*-try2-res-not-applied`).

## 6. Natywny kompilator Slang (§6)

**Kompilatory.** Referencja to kompilator z pakietu NVIDIA (`slang-2025.10.4-39-g496fab196`,
prywatny fork `rtx-remix-slang`) uruchamiany przez Wine. Natywny to publiczny Slang 2026.24.1
z jedną poprawką projektu. Te same flagi (`compile_shaders.py`). Identyczność bitowa nie jest
możliwa, bo to inne wersje kompilatora; publiczne wersje forka nie obsługują flag używanych przez
shadery Remix (etap III).

**Zestaw shaderów** (`.data/native/dxvk-shaders-slang-native-s7`): 609 nagłówków RTX, 649 modułów
SPIR-V, 0 błędów `spirv-val` (vulkan1.3), 199 s.

**Binarki:** `s7d` (Wine) i `s7slang` (natywny), ten sam kod runtime'u. Pierwsza budowa natywna
przerwała się na pełnym `/tmp` (ENOSPC w gcc, nie błąd Slanga); po przeniesieniu plików
tymczasowych do `.data` obie budowy przeszły bez ostrzeżeń.

**Porównanie** (`tools/diag/nrc_backend_study.sh`, 1080p, sceny default, manylights, interior,
bounces8 i dynamic, integratory IS, ReSTIR GI, NRC Tensor, SHaRC; po 3 przebiegi każdej binarki,
na przemian; `tools/diag/slang_compare_stats.py`, `slang-compare-stats.txt`):

| Kryterium | Wynik |
|---|---|
| Jakość względem zbieżnych referencji | bez różnicy: ±0,2 dB (IS, ReSTIR, SHaRC), do ±1 dB przy NRC (stochastyczne) |
| Powtarzalność w obrębie kompilatora | IS i ReSTIR: obrazy identyczne bitowo między przebiegami; NRC i SHaRC: 52–58 dB |
| Wine – natywny, ta sama konfiguracja | 54–59 dB (IS, ReSTIR: różnica stała, deterministyczna); NRC, SHaRC: 49,6–59 dB, czyli w zakresie zmienności między przebiegami |
| Regresja offscreen | `s7slang`: 20/20 przebiegów identycznych, walidacja Vulkan 0 błędów; względem referencji Wine `reference-stage5-nofma-v1`: średnia różnica 0,11, maks. 8, 0 % pikseli > 10 (test wymaga identyczności, więc nie przechodzi) |
| Wydajność | natywny wolniejszy we wszystkich 16 konfiguracjach: mediana czasu klatki +2,7 % (średnia geometryczna), p95 +9 % |
| Pamięć GPU | natywny 4–40 MiB mniej |
| Stabilność | 1 awaria startowa na 48 renderów natywnych (SIGSEGV w wątku `libnvidia-eglcore`, ten sam podpis co awaria `s6f` z kompilatorem Wine w §3) |

**Decyzja.**

- Zgodność funkcjonalna, walidacja SPIR-V i Vulkan oraz jakość obrazu natywnego kompilatora są
  wystarczające. Różnice obrazu są małe i stałe, bez przesunięcia jasności; nie znaleziono defektu
  kompilatora (zgodnie z etapem 5: dotyczą integratorów pośrednich).
- Natywny kompilator **nie zostaje domyślny**: generowany kod jest powtarzalnie wolniejszy
  (+2,7 % mediany, +9 % p95), a referencje regresji powstały z kompilatorem NVIDIA.
- Kompilator NVIDIA przez Wine pozostaje domyślny, referencyjny i fallback. Natywny jest
  obsługiwaną alternatywą do budowy bez Wine (`SLANGC=… tools/native/build_shaders.sh`).
- Warunki zmiany decyzji: natywny kod co najmniej tak szybki (np. nowsza wersja Slanga albo inne
  ustawienia optymalizacji) i osobny zestaw referencji dla shaderów natywnych.

## 7. Inwentaryzacja funkcji Windows – Linux (§7)

Stan: kod gałęzi `stage-7`, testy regresji (§9) i wcześniejsze raporty. „Niezależny odpowiednik”
oznacza własną implementację, bez ładowania ani emulowania zamkniętej biblioteki Windows.

| Funkcja | Windows | Linux | Dowód / test | Braki i możliwości |
|---|---|---|---|---|
| Przechwytywanie scen z gier | runtime w grze (D3D9) | gra Windows z oryginalnym runtime pod Wine (etap V); natywny frontend D3D9 w porcie, ale bez linuksowych gier D3D9 nie ma czego przechwytywać | capture `capture_2026-12-15_10-00-49.usd` | przechwytywanie natywne wymagałoby mostu do Wine/Proton (łańcuch DLL Windows); poza zakresem portu natywnego |
| RemixAPI | `remixapi` w `d3d9.dll` | `remixapi` w natywnym runtime (`HdRemix.so`, renderer offscreen, `build_runtime_so.sh`) | offscreen, hdremix_plugin, lifecycle | – |
| HdRemix (viewport Toolkitu) | `HdRemix.dll` (zamknięte) | `HdRemix.so`: własny delegat Hydry na runtime z kodu otwartego | testy toolkit (14), hdremix_plugin | awarie startowe sterownika (A1) ograniczane trybem `compileSafety`, nieusunięte (§1); nowe urządzenie Vulkan przy każdym otwarciu sceny (§2) |
| Materiały MDL (AperturePBR, Translucent) | MDL SDK w Toolkicie + mapowanie HdRemix | `omni.mdl` (Kit dla Linuksa) + mapowanie parametrów w `hdremixMaterialParams.cpp`, `sdrMdl` | remix_features (AperturePBR_Opacity, emisja, alpha test) | dowolne grafy MDL spoza zestawu Remix nie są tłumaczone (tak samo na Windows) |
| RTX IO | `rtxio.dll` (zamknięte) | własna dekompresja GDeflate (`VK_NV_memory_decompression` + CPU), pakowanie | rtxio_roundtrip, rtxio_gpu_probe, rtxio_load, rtxio_project | – |
| Narzędzia tekstur | NVTT (zamknięte) | `rtx_texconv` (natywne) | texture_tools, `omni.flux.nvtt.core` (21 testów) | – |
| Animacje i skinning (UsdSkel) | HdRemix | ExtComputation w delegacie | remix_features („skinned mesh”) | – |
| Cząsteczki | `RemixParticleSystem.dll` | natywny plugin USD `RemixParticleSystem` + system cząsteczek runtime'u | scene_features (cząsteczki widoczne i animowane) | – |
| PointInstancer | HdRemix | delegat | scene_features | – |
| DLSS SR / RR | NGX | oficjalne biblioteki NGX dla Linuksa | offscreen, upscaler_eval | – |
| DLSS FG / MFG | NGX + prezentacja | NGX `dlssg` dla Linuksa, `DxvkDLFGPresenter` w rendererze okienkowym | dlfg (Wayland, X11, 1–5 generowanych klatek), fg_quality | w viewporcie Toolkitu nie ma prezentacji (tak samo na Windows) |
| DLSS-NR | NGX | brak w publicznym SDK dla Linuksa | komunikat runtime'u, `hdremix_getdlssneuralrenderingstatus = 0` | niezależny odpowiednik oznaczałby własną sieć do rekonstrukcji; modele NVIDIA są zamknięte, więc realny jest tylko inny algorytm (np. rozszerzenie niezależnego upscalera `tue`) |
| NRC | `NRC_Vulkan.dll` (zamknięte) | niezależna implementacja, FP32 i rdzenie Tensor | nrc_linux, nrc_eval, toolkit_nrc, §5 | jakość ≈ SHaRC, poniżej ReSTIR GI w badanych scenach |
| SHaRC | kod otwarty | ten sam kod | sharc_audit (etap 6) | – |
| Reflex | `NvLowLatencyVk.dll` | `VK_NV_low_latency2` | dlfg (statystyki `[Reflex]`) | – |
| VR | OpenXR i OpenVR | OpenXR (Monado) | openxr_sim | OpenVR: brak natywnej ścieżki; SteamVR na Linuksie udostępnia OpenXR, więc wystarcza ścieżka OpenXR |
| Aftermath | biblioteka NVIDIA | biblioteka z Kita (`omni.gpu_foundation`) albo wskazana przez użytkownika | aftermath_linux, aftermath_kit | biblioteki nie rozpowszechniamy |
| Informacje o GPU (NVAPI) | NVAPI | NVML + właściwości Vulkan (`rtx_gpu_profile_linux.cpp`) | log `[GpuProfile] NVML …` | – |
| Eksport widocznego zbioru, MessageChannel | komunikaty Windows | brak | ostrzeżenie w logu | możliwa własna implementacja przez gniazdo Unix lub D-Bus; brak zgłoszonej potrzeby |
| ComfyUI | rozszerzenia Toolkitu | te same | comfyui (połączenie, workflow) | generowanie wymaga modeli użytkownika |
| REST i MCP | Toolkit | te same | services (REST :8011, MCP :18014) | – |
| Import i eksport projektów | Toolkit | te same + natywne `usdg.so`, `RemixCategories.so` | asset_packages, usdg, rtxio_project, testy jednostkowe `packaging.core` i `project_wizard.core` | – |
| Lokalizacja PL/EN | – | 1575/1575 komunikatów | l10n | – |

**Pozostałe braki:**

- DLSS-NR;
- OpenVR (zastępowalne przez OpenXR);
- natywne przechwytywanie gier bez Wine;
- eksport widocznego zbioru i MessageChannel.

**Komponenty zamknięte, z których port nadal korzysta:** sterownik NVIDIA, biblioteki NGX
(oficjalne dla Linuksa), Kit SDK (oficjalny dla Linuksa) i — opcjonalnie — biblioteka Aftermath
z Kita.

## 8. Pakiet diagnostyczny dla NVIDIA (§8)

Pakiet `.data/nvidia-report-package-draft-v6` (oraz `.tar.gz` z sumą SHA-256
`4ff804c31ebb7a8209cf1960e5719a783ab1be990654d23b82ddfd78e00f8e23`) zbudowano skryptem
`tools/diag/build_nvidia_package.py`. Wersje v1–v5 pozostały bez zmian. **Nic nie zostało wysłane
ani opublikowane.**

- `CLASSIFICATION.md` rozdziela znaleziska na kategorie:
  - A: sterownik NVIDIA;
  - B: kod upstream RTX Remix;
  - C: port na Linuksa;
  - D: biblioteki zewnętrzne.
- Nowe w v6:
  - `startup/recheck-20261219/`: wyniki ponownej kontroli trybów kompilacji, statystyki i stosy obu
    awarii A1 (`crash-stacks.txt`, bez linii poleceń i znaczników czasu);
  - `memory/attribution/`: przypisanie wzrostu pamięci (HdRemix/Storm, z edycjami i bez).
- Raport (`README.md`, z `docs/nvidia-driver-crash-report-en.md`) i klasyfikacja zawierają
  wniosek etapu 7: ograniczenie kompilacji zmniejsza częstość awarii A1, ale jej nie usuwa.
- Kontrola prywatności skryptu (nazwa użytkownika, nazwa hosta, katalog domowy, `/media/`, e-mail,
  boot id) dała 0 trafień. Ponowna kontrola ręczna `grep` (nazwa użytkownika, ścieżki, tokeny,
  hasła, adresy e-mail): trafienia tylko w opisie wzorców w `PRIVACY-CHECK.txt`. Pakiet ma 95
  plików, 8,9 MB.

## 9. Regresja i zamknięcie etapu (§9)

Środowisko: RTX 5090, sterownik 620.70.10, sesja graficzna użytkownika; przed testami sprawdzono
wolne miejsce (27 GB na dysku projektu, 8 GB w `/tmp`). Testy pod `systemd-inhibit`.

**Pełna regresja** (`tools/tests/run_full_regression.sh`,
`.data/tmp/full-regression-stage7-20261219`):

| Element | Wynik |
|---|---|
| runtime natywny, offscreen, lifecycle, RTX IO, NRC, OpenXR, Aftermath, upscalery, prywatność i pozostałe | rc 0 |
| testy jednostkowe rozszerzeń Toolkitu | 18/18 |
| testy Toolkitu (`remix_features`, `scene_features`, `integration`, `ai_settings`, `l10n`, `texture_tools`, `rtxio`, `usdg`, `services`, `comfyui`) | PASS |
| `depth` (głębia z HdRemix) | FAIL |
| `fg_quality` (generowanie klatek, 10 konfiguracji) | FAIL: `wayland fg4` SIGSEGV |

**Wyjaśnienie dwóch porażek.**

- `depth`:
  - Pierwszy odczyt głębi miał wartość 1,0 wszędzie. Test czekał stałe 120 klatek, a po
    wprowadzeniu dławika kompilacja startowa trwa dłużej, Remix zaś nie path trace'uje podczas
    kompilacji (§4).
  - Test dostał to samo czekanie na koniec kompilacji co pozostałe testy HdRemix (a52272d).
  - Z czekaniem przeszło 5 przebiegów na 5. Z `HDREMIX_TEST_NO_SHADER_WAIT=1` zawiodły 3 na 3,
    co potwierdza przyczynę.
- `fg_quality`:
  - W pełnej regresji jedna konfiguracja (`wayland fg4`), a w powtórce inna (`x11 fg3`) skończyła
    się SIGSEGV w rendererze okienkowym.
  - Oba zrzuty mają podpis A1 (`libnvidia-glcore + 0xe7234b <- +0xe428fc <- +0xa024d4`, wątek
    sterownika).
  - Pozostałe konfiguracje przeszły z jakością jak w etapie 6 (PSNR klatek generowanych
    49,6–50,0 dB, na poziomie szumu).
  - Renderer okienkowy nie używa dławika, a ścieżka trybu `off` w DXVK jest niezmieniona
    (sprawdzono różnicę kodu).
  - W etapach 5 i 6 test przechodził. Cache stanów renderera okienkowego urósł od tamtego czasu
    z ok. 1 090 do ok. 1 320 wpisów. Wiąże się to z większą kompilacją startową, tak jak w Kit,
    ale to korelacja, nie dowód.

**Dodatkowe testy.**

| Test | Wynik |
|---|---|
| nrd_orbit (`run_nrd_orbit_check.sh`, `s7d`, start przy GPU ≤ 47 °C) | PASS: 20/20 renderów powyżej granic pojedynczego renderu (najmniej 77,04 dB, granica 69,52; SSIM ≥ 0,99998), mediana partii 79,17 dB ≥ 78,47 |
| aftermath_kit, pętla 4 warianty × 10 (`aftermath`, `plain`, `_drvcold`) | 40/40 sprawdzeń edycji materiału i transformacji PASS; 1 przebieg `plain` zakończony awarią A1 przy starcie (glcore `+0xe7234b`) |
| NRC w viewporcie (§5) | PASS |
| regresja offscreen `s7d` | PASS (identyczność z referencją, walidacja Vulkan 0 błędów) |

**Ocena etapu.**

- Etapu nie uznano za zakończony na podstawie większości testów. Wszystkie porażki
  przeanalizowano:
  - `depth`: wada testu, poprawiona i potwierdzona;
  - pozostałe: awaria sterownika A1.
- **Problem zewnętrzny nierozwiązany: A1** (sporadyczny SIGSEGV w wątku sterownika NVIDIA
  620.70.10 przy starcie urządzenia).
  - Występuje w Toolkicie, rendererze offscreen i rendererze okienkowym.
  - Reproduktor: `driver_init_stress` (pakiet `reproducer/`), test `scene_features` w Toolkicie,
    `run_fg_quality_eval.sh`.
  - Obejście: tryb `compileSafety` w Toolkicie zmniejsza częstość (6/27 → 1/73 w trybie
    `startup`), nie usuwa jej. Przy awarii w teście wystarczy ponowne uruchomienie.
  - Ryzyko: rzadka awaria Toolkitu przy otwieraniu sceny i rzadka awaria rendererów natywnych
    przy starcie; danych projektu nie traci (awaria przy inicjalizacji).
- Pozostałe ryzyka:
  - brak plateau pamięci w wielogodzinnej pracy Toolkitu (głównie Kit/Toolkit, §2);
  - zawieszenie inicjalizacji delegata HdRemix (1 raz w 40 startach, §1, przyczyna nieustalona).

**Zestawy łatek, odtworzenie i kopia.**

- `tools/port/export_patches.sh`: `patches/dxvk-remix` 76 łatek (5 nowych w etapie 7),
  `patches/toolkit-remix` 22 łatki (3 nowe); bazy upstream bez zmian (`sources.conf`).
- Odtworzenie przez `git am` na czystych worktree od commitów bazowych
  (`.data/tmp/am-verify-stage7-20261219/RESULT.txt`): drzewa identyczne z gałęziami `stage-7`
  w obu repozytoriach (dxvk-remix `ff8b560c…`, toolkit-remix `1db46c52…`).
- Tagi lokalne `stage-7-complete` w trzech repozytoriach; kopia `git bundle` z sumami SHA-256
  w `backup/20261219-stage7-complete` (`git bundle verify` dla każdego pakietu). Nic nie
  wypchnięto ani nie opublikowano. AppImage nie przygotowywano.

## Po zamknięciu etapu (19–20.12): błąd upstream w passie nieba

Na prośbę użytkownika („kontynuuj”) zbadano otwarte problemy z §9. Dane:
`.data/diag/windowed-a1-cache-20261219`, `.data/diag/hang-hunt-20261219`,
`.data/diag/sky-stencil-fix-20261219`.

**Wzrost cache stanów DXVK.**

- Narzędzie `tools/diag/dxvk_state_cache_diff.py` rozkłada plik cache na wpisy.
- W cache Toolkitu 35 409 z 35 483 wpisów i w cache renderera okienkowego wszystkie 1 395 wpisów
  to ta sama para shaderów (vertex `59ca6beb…`, fragment `69a1b6f8…`, pass nieba). Wpisy różnią
  się wyłącznie bajtami stanu stencila.
- Przy tej samej binarce i scenie cache renderera okienkowego rósł o ok. 4 wpisy na start, a cache
  Toolkitu urósł w dwa dni z ok. 9 600 do 35 483 wpisów.

**Przyczyna (kategoria B, kod upstream).** `rtx_sky_compositor.cpp` (commit NVIDIA `25d06ac6`,
także w upstream `0c86b585`) deklaruje `DxvkDepthStencilState depthStencil;` bez inicjalizacji
i ustawia tylko pola głębi. `stencilOpFront` i `stencilOpBack` zawierają przypadkowe wartości ze
stosu, a DXVK wlicza je do klucza potoku także przy wyłączonym teście stencila. Pass nieba tworzył
więc wciąż nowe warianty potoku, które:

- trafiały do cache i były kompilowane przy każdym tworzeniu urządzenia (prewarm);
- w trakcie pracy wstrzymywały path tracing (`asyncShaderCompilationActive`), co dawało
  nieaktualny obraz; w dwóch przebiegach szukania zawieszenia `compiling 1` trwało ponad 3000
  klatek.

**Poprawka:** `DxvkDepthStencilState depthStencil = {};` (dxvk-remix `1a08f70b`), binarki `s7e`.
Szkic zgłoszenia `docs/upstream-contributions/issues/issue-22-…` i łatka `0017` (niepublikowane).

**Weryfikacja** (stare pliki cache nietknięte, każda próba ze świeżym katalogiem
`DXVK_STATE_CACHE_PATH`):

| Pomiar | Przed (`s7d`) | Po (`s7e`) |
|---|---|---|
| Regresja offscreen | – | identyczna bitowo z referencją, 20/20 powtarzalnych, walidacja Vulkan 0 błędów |
| Cache renderera okienkowego | +ok. 4 wpisy na start | 1 wpis przez 19 startów |
| `fg_quality` | porażki „presented counts” w 4 z 6 ewaluacji z dużym cache; 2 awarie A1 w 3 ewaluacjach regresji | 3 ewaluacje: 30/30 konfiguracji PASS, 0 awarii (60 startów) |
| Cache Toolkitu po 33 sesjach testów (1 617 urządzeń) | rósł do 35 tys. | ok. 60 wpisów |
| Czas sesji testów Toolkitu (mediana) | 311 s (25 sesji, stary cache) | 153 s (30 sesji) |
| Czekanie na kompilację przed zrzutem | 330–390 klatek | brak |
| Awarie A1 / inne błędy w sesjach Toolkitu | 0 / 2 na 25 (`compiling 1` bez końca) | 0 / 0 na 33 |

- Wskaźnik przycięć pierwszych 300 klatek wypada gorzej (> 100 ms: 5,9 zamiast 2,6 na test). Log
  klatek HdRemix pokazuje, że to jedna klatka ok. 300 ms po każdym otwarciu sceny (co ok. 60
  klatek testu). Wcześniej przy otwarciu sceny trwała kompilacja, więc pierwsza pełna klatka była
  odsuwana i niewidoczna w tym oknie. Nie jest to nowe ciągłe przycinanie, ale koszt pierwszej
  klatki sceny pozostaje do zbadania.
- Awaria A1: 0 na 33 sesje z poprawką wobec 1 na 73 (`startup`) przed nią. Ta różnica nie jest
  istotna statystycznie; nie twierdzimy, że poprawka usuwa A1. Zgadza się natomiast z obserwacją,
  że A1 występuje w czasie intensywnej kompilacji potoków, a poprawka usuwa tysiące zbędnych
  kompilacji przy starcie.
- W pakiecie dla NVIDIA (v7) dopisano, że część obciążenia kompilacją przy starcie, przy którym
  występowała A1, pochodziła z tego błędu aplikacji. Sama awaria w wątku sterownika pozostaje
  błędem sterownika.

**Inne wyniki po zamknięciu etapu.**

- Seria 6 + 6 ewaluacji `fg_quality` (duży zamrożony cache wobec pustego): porażki „presented
  counts” tylko z dużym cache (5 na 60 konfiguracji), 1 awaria A1 w wariancie z pustym cache (po
  kilkunastu startach cache zapełniał się od nowa tym samym błędem).
- Szukanie zawieszenia (25 sesji, zapis stosów `gdb` przy przekroczeniu czasu zrzutu,
  `tools/tests/hang_diag.py`): zawieszenia nie odtworzono; 2 przebiegi zawiodły przez
  niekończącą się kompilację, wyjaśnioną wyżej.
- `/tmp/hdremix_linux_textures` usunięto za zgodą użytkownika.
