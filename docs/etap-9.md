# Etap 9 – limit pętli głównej, pula urządzeń, gry, Remix API, VR, badanie neuronowe

Gałęzie: `stage-9` w repozytorium głównym, w `sources/dxvk-remix` i w `sources/toolkit-remix`.
Gałąź `stage-9` **nie jest opublikowana** (brak zgody). Domyślna gałąź na GitHubie: `stage-7`.
Wyniki pomiarów: `.data/diag/stage9-20261222/`.

## 0. Zabezpieczenie etapu 8 i GitHub (§1)

- Opublikowano gałąź `stage-8` i tag `stage-8-complete` (zgoda z 22.12). Kopia przed publikacją:
  `backup/20261222-stage8-complete` (zweryfikowana).
- **Drugie przepisanie historii (za zgodą, 22.12 07:21).** W opublikowanej historii były dwa zrzuty
  ekranu (`docs/zrzut-en.png`, `docs/zrzut-pl.png`) ze ścieżką projektu zawierającą nazwę
  użytkownika. Na `stage-9` ścieżkę zamalowano („<project>/Main Project.usda”). Następnie
  `git filter-branch --index-filter` zastąpił dwa stare bloby zamalowanymi we wszystkich
  gałęziach. Sprawdzono: żaden stary blob nie jest osiągalny, a jedyne różnice drzew to te dwa
  pliki. Wypchnięto 8 gałęzi i 9 tagów (bez `stage-9`); na zdalnym repozytorium stary blob nie jest
  osiągalny, HEAD to nadal `stage-7`. Kopia przed przepisaniem:
  `backup/20261222-pre-rewrite2/root.bundle` (+ SHA256), mapa commitów:
  `.data/tmp/filter-branch2.log`.
- **Odtwarzalność ze świeżego klonu:** `git clone --branch stage-8` z GitHuba i
  `tools/bootstrap.sh sources` dały drzewa `dxvk-remix`, `toolkit-remix` i NRD identyczne
  z lokalnymi (`HEAD^{tree}`). Pełnej budowy z tego klonu nie powtarzano.
- **Łatki `stage-9`:** dxvk-remix 87, toolkit-remix 28. `git am` na przypiętych bazach daje
  dokładnie drzewa `stage-9`.

## 1. Limit pętli głównej Toolkitu (§2)

Domyślnie 60 Hz, tylko na Linuksie (`mainLoopRateLimitLinux = 60`). Preferencje → HdRemix Renderer
→ Częstotliwość odświeżania interfejsu: 30 Hz, 60 Hz (domyślnie), 120 Hz, Bez ograniczenia; zmiana
działa od razu. `RTX_KIT_MAIN_LOOP_LIMIT` nadpisuje limit na czas jednego uruchomienia (testy).
Windows bez zmian. Tłumaczenia w `tools/l10n/batches/stage9.json`.

Pomiar (prawdziwy projekt, viewport HdRemix, 120 s w stanie ustalonym; GPU bez obciążenia 58,7 W):

| Limit | aktualizacje/s | kliknięcie UI p50 | edycja | REST | MCP | rdzenie CPU | GPU | submit/s |
|---|---|---|---|---|---|---|---|---|
| 30 | 29,5 | 232 ms | 33 ms | 13,5 ms | 50,6 ms | 0,51 | 78,5 W | 524 |
| 60 | 59,7 | 115 ms | 16,7 ms | 11,8 ms | 33,6 ms | 0,81 | 111,9 W | 1062 |
| 120 | 118,8 | 57 ms | 8,3 ms | 4,8 ms | 25,5 ms | 1,41 | 165,9 W | 2105 |
| bez limitu | 369 | 16,7 ms | 4,4 ms | 2,1 ms | 20,7 ms | 1,99 | 175,6 W | 3496 |

- Manipulatory: przeciąganie odświeża się z częstotliwością limitu (30/60/120), bez limitu 210/s.
- Viewport: 29,7 / 58,9 / 116,9 / 55,5 kl./s (bez limitu viewport zwalnia, bo pętla UI zabiera czas).
- Testy funkcjonalne Toolkitu przy 60 Hz (`remix_features`, `scene_features`, `integration`,
  `comfyui`, `services`): wszystkie rc=0. ComfyUI, REST i MCP działają przy każdym limicie.
- Pamięć: liczba `vkQueueSubmit` rośnie liniowo z limitem, a z nią pamięć sterownika (A7).
  Dwuminutowe nachylenia RSS są zbyt zaszumione; wnioski o pamięci – rozdz. 6.

## 2. Pula urządzeń HdRemix (§3)

Jedno urządzenie Vulkan jest zachowywane po zniszczeniu delegata i używane przez następny.
Przy przejęciu: czyszczenie sceny i `RtxContext::requestHistoryReset()` (historia czasowa,
NRC, SHaRC). **Od tego etapu włączona domyślnie.** Wyłączenie: Preferencje → HdRemix Renderer →
Pula urządzeń (po ponownym uruchomieniu), `--/exts/lightspeed.hydra.remix/devicePool=false` albo
`RTX_HDREMIX_DEVICE_POOL=0` (zmienna ma pierwszeństwo).

Poprawki znalezione w weryfikacji:
- niebo z Remix API (dome/sky) nie było czyszczone, gdy przestawało być rysowane – projekt B
  pokazywał niebo projektu A (PSNR 9 dB). Poprawka `drewApiSkyLastFrame` w `rtx_context.cpp`;
  teraz 37,4 dB, a reszta różnicy to szum o średniej ≈ 0 z innego indeksu klatki;
- reset historii przy przejęciu urządzenia (`d46e55ac`).

Weryfikacja (`tools/tests/run_hdremix_pool_verify.sh`, przebiegi bez puli i z pulą, porównanie
obrazów): 100 ponownych otwarć, przełączanie projektów A/B, materiały i tekstury o tych samych
identyfikatorach (sceny czerwona/niebieska o tych samych ścieżkach), animacja osi czasu,
cząsteczki, zmiana koloru światła, zmiana rozdzielczości 1920/960, zmiana backendu Storm→Remix,
wczesna klatka. Wszystkie sondy PASS w obu trybach. Ponowne otwarcie p50: 2,91 s bez puli,
0,22 s z pulą; utworzone urządzenia: 110 wobec 1. Najgorszy PSNR: 37,4 dB (projekty), sceny
syntetyczne 48–57 dB.

**Zamknięcie Toolkitu:** Kit kończy proces bez niszczenia ostatniego delegata (w obu trybach puli
nie ma logów zamykania), więc handler `atexit` bezczynnego urządzenia się nie wykonuje. Zasoby
zwalnia system przy końcu procesu. Kryterium testu: FAIL dopiero przy więcej niż 2 urządzeniach
pozostawionych na końcu.

**Seria A1 (40 sesji Toolkitu z pulą, 40 bez; `kit_safety_startup`):**

| | z pulą | bez puli |
|---|---|---|
| awarie sterownika (SIGSEGV `libnvidia-glcore+0xe7224d`) | 0 | 3 |
| inne błędy | 1 zawieszenie przy starcie (pusty log), 1 raz mapa normalnych bez efektu | 1 nieobsłużony wyjątek w teście |

- Komputer **nie był w pełni bezczynny**: w tym samym czasie działały procesy innego agenta
  (postgres, sondy). Seria bez puli została przerwana po 25 przebiegach razem z sesją KDE
  (17:18) i dokończona 15 przebiegami (`a1-nopool-b`).
- 0 z 40 wobec 3 z 40 nie jest różnicą istotną statystycznie (test dokładny Fishera, p ≈ 0,24).
  Kierunek jest zgodny z mechanizmem: bez puli każda scena tworzy nowe urządzenie, a A1 występuje
  przy starcie urządzenia.
- „Mapa normalnych bez efektu” wystąpiła raz w 322 przebiegach od etapu 5 i tylko z pulą.
  Tekstura wczytała się tak samo jak w udanych przebiegach; zrzut zrobiono 1,9 s po przejęciu
  urządzenia. Przyczyny nie ustalono – może to być wyścig wczytywania tekstury albo pozostałość
  puli. Sprawa jest otwarta.
- Zawieszenie przy starcie (pusty log `scene_features`) – przyczyny nie ustalono.

Decyzja: pula włączona domyślnie zgodnie z poleceniem (testy weryfikacyjne przeszły), z dwoma
powyższymi zastrzeżeniami opisanymi jako otwarte.

## 3. Gry, Proton, VR, Remix API (§4)

### Gry (Wine)

Dwie gry legalnie dostępne bezpłatnie (Epic pozwolił na ich dystrybucję): Unreal Tournament GOTY
i Unreal Gold, z łatkami OldUnreal 469f / 227k (renderer Direct3D 9). `tools/game/fetch_unreal_games.sh`
(sumy SHA-256), `tools/game/install_oldunreal_game.sh`.

Błędy znalezione po drodze:
- plik ini z płyty wybiera renderer programowy (`SoftDrv`, `FirstRun=0`); pierwsze przechwycenie UT
  miało 2 siatki i 1 teksturę, a test i tak dał PASS. Instalator ustawia teraz D3D9Drv w ini gry,
  a test cyklu wymaga minimalnej liczby siatek i tekstur;
- po przerwaniu gry przez limit czasu gra Unreal przy następnym starcie pyta o tryb awaryjny
  (`System/Running.ini`); skrypt przenosi ten plik przed każdym startem;
- test odtworzenia moda porównywał tylko obraz z modem i bez; w UT klatka 1200 była szarym
  przejściem, a 0,72 % różnych pikseli dało PASS. Teraz jest przebieg kontrolny bez moda (base2)
  i ostrzejsze kryterium.

| Krok | UT GOTY | Unreal Gold |
|---|---|---|
| przechwycenie (Wine) | 164 siatki, 18 tekstur | 95 siatek, 13 tekstur |
| PBR (ComfyUI), projekt, ingest, edycja, ponowne otwarcie, render | PASS | PASS |
| pakowanie moda | PASS | PASS |
| odtworzenie moda w grze | *ponowny przebieg z kontrolą: rozdz. 8* | *jw.* |

### Proton

GE-Proton 11-17 (domyślnie) i 10-34 (bez NVAPI), RemixSample:
- z DXVK-NVAPI runtime zatrzymuje się przed pierwszą klatką ray tracingu; wyłączenie Reflex
  (`rtx.reflexMode = 0`) nic nie zmienia;
- z `PROTON_DISABLE_NVAPI=1` ray tracing się inicjalizuje, ale klatka nie dociera do okna
  (most czeka na semafor Present);
- pod zwykłym Wine (staging 12.0-rc3) wszystko działa.
Proton jest opisany jako niedziałający. Przy okazji: po upływie limitu czasu Proton zostawiał
działającą grę (4 kopie RemixSample) – `remix_wine_run.sh` kończy teraz procesy prefiksu.

### OpenVR / OpenComposite

Natywny dostawca OpenVR (`dxvk_openvr.cpp`) ładuje `libopenvr_api.so`: jeśli aplikacja już go
wczytała albo jeśli wskazuje go `RTX_OPENVR_API`, tak jak na Windows. OpenComposite (GPL-3.0)
zbudowany w `.data/src/OpenOVR`; Valve `libopenvr_api.so` (BSD-3) w `.data/tools/openvr-api`.
Test: `remixapi_startup_test` z `VR_PATHREG_OVERRIDE` (własny plik vrpath, bez zmian w
`~/.config`) → OpenComposite → OpenXR Monado 25.1.0 z symulowanym HMD. Runtime znalazł
kompozytor, OpenComposite uruchomił sesję OpenXR, a urządzenie dostało 4 dodatkowe
rozszerzenia (m.in. `VK_KHR_dedicated_allocation`, `VK_KHR_external_fence_fd`). Na prawdziwych
goglach nie testowano.

### Remix API

`remixapi_Startup` / `Present` / `Shutdown` na Linuksie z oknem natywnym (`remixapi_LinuxWindow`:
X11 lub Wayland, z rozmiarem). Present przebudowuje swapchain po zmianie rozmiaru, `hwndOverride`
przełącza okno, bez okna (`forceNoVkSwapchain`) obraz zwraca `dxvk_GetExternalSwapchain`
(semafory 0, bo Present czeka na klatkę). Startup otwiera log runtime'u. Test
`tools/native/tests/remixapi_startup_test.cpp` (4 fazy, zrzuty okien przez xwd): PASS w 3 z 4
przebiegów pierwszej serii (w pierwszym zawiodło narzędzie zrzutów, nie runtime), później PASS
z SKIP dla zrzutów, gdy okno było zasłonięte.

Pozostałe funkcje bez odpowiednika: `dxvk_CreateD3D9`, `dxvk_RegisterD3D9Device`,
`dxvk_GetVkImage`, `dxvk_CopyRenderingOutput` z `IDirect3DSurface9` – zależą od D3D9. Natywne
odpowiedniki: `remixapi_dxvk_RegisterNativeDevice`, `remixapi_native_CopyRenderingOutput`,
`remixapi_dxvk_SetDefaultOutput` (etap 8), `dxvk_GetExternalSwapchain` (etap 9).

## 4. Neuronowe ulepszanie obrazu (§5)

Szczegóły: `docs/neuronowe-ulepszanie-obrazu.md`. Niezależny prototyp (G-bufory z renderera,
zdjęcia CC0, GAN w stylu EPE) po 60 000 krokach **nie osiąga celu**: KID do zdjęć 0,300 wobec
0,285 bez sieci, 6× więcej migotania, 30,8 ms przy 1080p. Nie jest włączony w runtime i nie jest
nazywany DLSS-NR.

## 5. Zgłoszenia dla NVIDIA (§7)

`docs/nvidia/`: osobne projekty A1, A3, A7 (instrukcja, reproduktor, pomiary, środowisko).
Pakiet: `tools/diag/build_nvidia_package.py` tworzy `reports/A1|A3|A7` z danymi etapów 5–9
(w tym seria A1 z rozdz. 2 i pomiary limitu pętli dla A7); kontrola prywatności 0 trafień.
**Nic nie zostało wysłane.**

## 6. Pamięć (§6)

*Uzupełnione po zakończeniu długich przebiegów: rozdz. 8.*

## 7. Audyt funkcjonalny względem Windows

| Obszar | Windows | Linux (etap 9) |
|---|---|---|
| Toolkit: projekty, import/eksport, pakowanie, REST, MCP, ComfyUI | tak | tak |
| Viewport HdRemix | tak | tak, z pulą urządzeń |
| Limit pętli głównej | brak (zachowanie Kit) | 60 Hz domyślnie, preferencja |
| Runtime: NRD, DLSS SR/RR/FG, Reflex, RTX IO, SHaRC, NRC | tak | tak (NRC – niezależna implementacja) |
| DLSS-NR (3D-Guided Neural Rendering) | tak | **nie** (brak SDK dla Linuksa) |
| OpenXR | tak | tak |
| OpenVR | tak | tak (SteamVR/OpenComposite; testowane z symulowanym HMD) |
| Remix API: Startup/Present z oknem | tak (HWND) | tak (X11/Wayland) |
| Remix API: funkcje D3D9 | tak | nie dotyczy; natywne odpowiedniki |
| Przechwytywanie gier | natywnie | runtime Windows przez Wine (Proton – nie działa) |
| Eksport widocznego zbioru, MessageChannel | tak | tak (etap 8) |

## 8. Wyniki uzupełnione po długich przebiegach

*W trakcie (chain5/chain6).*

## Moje błędy w tym etapie

- Pierwszy cykl UT dał PASS na przechwyceniu z renderera programowego; nie sprawdzałem zawartości
  przechwycenia. Poprawione kryterium.
- Test odtworzenia moda przepuścił szarą klatkę (0,72 % pikseli). Dodano przebieg kontrolny.
- Uruchomione przez Protona gry działały dalej po limicie czasu (4 kopie RemixSample obciążały GPU
  podczas innych testów).
- Edytowałem `run_remaster_cycle.sh`, gdy działał – przerwałem tamten przebieg i powtórzyłem go.
- Łańcuch testów uruchomiony z aplikacji zginął razem z sesją; teraz działa w osobnym `systemd-run --scope`.
- `extract_strings.py --write` bez `--framework` przepisał katalog `en.json`; przywróciłem plik
  z gita i użyłem udokumentowanego wywołania.
- Polecenia na ścieżkach ze spacjami bez cudzysłowów (bundle) – nic nie usunięto, powtórzone skryptem.
