# Neuronowe ulepszanie obrazu na Linuksie (etap 9, §5)

Ten dokument opisuje, co sprawdzono w etapie 9 w miejsce DLSS-NR / generatywnego renderowania
NVIDIA, którego nie ma dla Linuksa. Opisana tu praca jest **niezależnym badaniem**. To nie jest
DLSS-NR ani jego zamiennik i tak jej nie nazywamy. Kod jest w `tools/neural/`, dane i wyniki
w `.data/neural/` (nie są publikowane).

## 1. Stan rzeczy

- DLSS-NR na Linuksie: biblioteka NGX z SDK 310.9.16 nie ma linuksowego
  modułu tej funkcji. Runtime to wykrywa i zgłasza w logu
  (`[NGX] DLSS-NR on Linux: available=0 … FeatureNotFound`). Denoiser NRD działa w jego miejsce.
- DLSS 5 („3D-Guided Neural Rendering”, marzec 2026): według publikacji NVIDIA jest to jednokrokowy
  model dyfuzyjny w przestrzeni pikseli. Na wejściu dostaje kolor i wektory ruchu klatki z silnika
  i działa jako ostatni etap potoku. Nie ma kodu ani wag do użycia poza SDK NVIDIA, a SDK nie ma
  wersji dla Linuksa. Nie da się go więc ani użyć, ani odtworzyć.

## 2. Dostępne podejścia i ich licencje

| Praca | Na wejściu | Kod / wagi | Licencja | Czy da się użyć w porcie |
|---|---|---|---|---|
| Enhancing Photorealism Enhancement (EPE, Intel Labs 2021) | obraz + G-bufory, przeciwstawna strata, dobór łatek | kod na GitHubie (isl-org), bez pliku licencji | brak licencji = wszystkie prawa zastrzeżone | **nie** (kodu nie wolno przejąć); użyto tylko opublikowanych idei: modulacji cech przez G-bufory i przeciwstawnej straty na łatkach |
| DiffusionRenderer (NVIDIA 2025), wersja akademicka | G-bufory + oświetlenie → obraz (dyfuzja wideo) | kod i wagi | NVIDIA Source Code License; model bazowy Stable Video Diffusion na licencji Stability AI Community | tylko do badań, przy zachowaniu obu licencji; zbyt wolny do czasu rzeczywistego (model wideo, wiele kroków) |
| Cosmos DiffusionRenderer (NVIDIA 2025) | jw., 7B | wagi na Hugging Face | NVIDIA Open Model License | możliwy jako narzędzie offline (np. podgląd w Toolkit), nie jako etap klatki |
| RGB↔X (Adobe Research, SIGGRAPH 2024) | kanały materiałowe → obraz (dyfuzja) | kod na GitHubie, wagi na HF | w repozytorium jest plik LICENSE; jego treści nie sprawdzono | do decyzji po przeczytaniu licencji; offline |
| DLSS 5 | kolor + wektory ruchu | brak | zamknięty | nie |

Wniosek: żaden otwarty model generatywny o zgodnej licencji nie mieści się w budżecie klatki.
Do czasu rzeczywistego pozostaje mała sieć uczona od zera, na danych z tego portu, w duchu EPE.

## 3. Prototyp (tools/neural/)

- **Dane z renderera:** `remix_offscreen_render` zapisuje surowe G-bufory
  (`OFFSCREEN_DUMP_RAW_DIR`, `OFFSCREEN_DUMP_RAW_FRAMES=every:N`, `OFFSCREEN_DUMP_RAW_ONLY`):
  albedo, normalne (oktaedryczne), liniową głębię widoku i wektory ruchu, razem z kolorem.
  Na tej podstawie powstało 12 sekwencji (3 sceny × kamery × oświetlenia, 384×216, 120 klatek).
  Sekwencje „interior” są czarne i loader je pomija.
- **Dane rzeczywiste:** 150 HDRI CC0 z Poly Haven (`fetch_cc0_hdri.py`, lista w `MANIFEST.tsv`),
  z których wycięto 3600 kadrów perspektywicznych 256×256 z mapowaniem ACES.
- **Sieć:** enkoder G-buforów z modulacją FiLM, mały U-Net (32/64/96 kanałów) z ograniczoną
  poprawką (residual ≤ 0,35), wejście z poprzednim wynikiem przesuniętym wektorami ruchu,
  dyskryminator PatchGAN z normalizacją spektralną.
- **Straty:** hinge GAN względem zdjęć, strata struktury (zachowanie obrazu z renderera),
  strata czasowa (zgodność z przesuniętą poprzednią klatką), kara za wielkość poprawki.
- **Ocena (`evaluate.py`):** KID (Inception v3) względem zdjęć, SSIM względem obrazu wejściowego,
  błąd czasowy, czas klatki 1080p (fp16).

## 4. Wyniki (60 000 kroków, 32 min na RTX 5090)

| Miara | Obraz z renderera | Po sieci | Ocena |
|---|---|---|---|
| KID do zdjęć (mniej = bliżej) | 0,285 | 0,300 | gorzej |
| SSIM do obrazu z renderera | 1 | 0,639 | struktura częściowo zniszczona |
| Błąd czasowy | 0,0078 | 0,0478 | 6× więcej migotania |
| Czas 1080p fp16 | — | 30,8 ms | za wolno na etap klatki przy 60 Hz |

Dyskryminator wygrywa od początku (strata D ≈ 0,001 przez cały trening). Generator dostaje wtedy
gradient, który uczy go wzorów z panoram HDRI zamiast realizmu: na obrazach widać smugi i
wzory nałożone na scenę (`.data/neural/run1/eval/*.png`).

**Prototyp nie spełnia celu i nie jest włączony w runtime.** Nie jest to filtr udający
renderowanie generatywne. Jest to wynik badania, które pokazuje, czego brakuje.

## 5. Przyczyny i co dalej

1. **Rozjazd treści danych:** sceny testowe (kule, sześciany, płaszczyzna) i plenerowe panoramy
   mają zupełnie inny rozkład układu sceny. EPE wskazuje to jako główne źródło artefaktów i
   rozwiązuje je doborem łatek o podobnej semantyce. Trzeba dobrać dane rzeczywiste do treści
   gier (wnętrza, architektura, materiały) albo użyć dopasowania łatek po cechach.
2. **Za silny dyskryminator:** mniejsza waga straty przeciwstawnej, regularyzacja R1, wolniejsze
   uczenie D, wczesne zatrzymanie po KID na zbiorze kontrolnym.
3. **Za mało danych z renderera:** 12 sekwencji 384×216. Potrzeba przechwyceń z prawdziwych gier
   (teraz dostępne: UT GOTY, Unreal Gold).
4. **Koszt:** 30,8 ms przy 1080p. Mieszczenie się w 2–4 ms wymaga mniejszej sieci przy niższej
   rozdzielczości (np. połowa, z upscalerem), TensorRT albo shaderów kooperatywnych (Slang/Vulkan).
5. **Ścieżka offline:** Cosmos DiffusionRenderer (NVIDIA Open Model License) jako narzędzie do
   podglądu lub do generowania tekstur w Toolkit, nie do każdej klatki.

Nic z tego nie jest włączone domyślnie. Wszystkie dane uczące (HDRI CC0, render z portu) mają
licencje pozwalające na użycie. Pamięć podręczna modelu Inception jest w `.data/neural/torch-cache`
(jeden plik trafił wcześniej do `~/.cache/torch`, zanim przestawiono `TORCH_HOME`).
