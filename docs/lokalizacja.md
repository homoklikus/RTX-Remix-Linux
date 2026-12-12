# Lokalizacja interfejsu RTX Remix Linux

## 1. Architektura

System lokalizacji to jedno rozszerzenie Kitu: `lightspeed.l10n`
(`sources/toolkit-remix/source/extensions/lightspeed.l10n`). Ładuje się z
najwyższym priorytetem (`order = -300000`), więc teksty są tłumaczone zanim
powstanie pierwsze okno.

| Warstwa | Plik | Zadanie |
| --- | --- | --- |
| Katalogi | `data/l10n/en.json`, `data/l10n/pl.json`, `data/l10n/languages.json` | teksty źródłowe, tłumaczenia, lista języków |
| Silnik | `lightspeed/l10n/catalog.py` | wczytywanie katalogów, `tr()`, `ntr()`, polskie liczebniki |
| Przechwytywanie UI | `lightspeed/l10n/ui_hook.py` | podmiana klas `omni.ui`, tłumaczenie tekstów i podpowiedzi |
| Czcionki | `lightspeed/l10n/fonts.py` + `tools/l10n/patch_fonts.py` | glify spoza Latin-1 w atlasie |
| Menu | `lightspeed/l10n/menu.py`, `menu_texts.py` | wybór języka, informacja o restarcie |
| Start | `lightspeed/l10n/extension.py` | wykrywanie języka, zapis wyboru, spięcie całości |

Tłumaczenie dopasowuje dokładny tekst angielski do wpisu w katalogu. Teksty
nieznane pozostają bez zmian, więc identyfikatory, ścieżki, nazwy plików,
primów, tras REST i narzędzi MCP nie są modyfikowane.

### 1.1. Bezpieczeństwo przechwytywania

* Każdy widget pamięta **oryginalny tekst źródłowy** w atrybucie
  `_l10n_source_<właściwość>`; getter `text`/`title`/`tooltip` zwraca wartość
  źródłową, a nie wyświetlaną. Dzięki temu kod aplikacji (porównania, testy,
  zapis) widzi niezmienione dane.
* Pola edytowalne (`StringField`, `TextEditor`, `IntField`, `FloatField`,
  `MultiField`, `ColorWidget`) **nie są w ogóle** objęte tłumaczeniem — tekst
  wpisany przez użytkownika nigdy nie jest podmieniany.
* Kolizje tłumaczeń (wiele tekstów → ta sama polska forma) nie mają znaczenia:
  nie ma tłumaczenia zwrotnego, źródło jest trzymane per instancja.
* Nazwy plików, katalogów, ścieżki USD, nazwy primów, trasy REST i nazwy
  narzędzi MCP nie występują jako klucze katalogu, więc pozostają nietknięte.

## 2. Struktura plików tłumaczeń

```json
{
  "language": "pl",
  "meta": {
    "name": "Polski",
    "name_en": "Polish",
    "locale": "pl_PL",
    "glyph_map": {"ż": 176, "ł": 167}
  },
  "plurals": [
    {"en_other": "{n} assets",
     "forms": {"one": "1 zasób", "few": "{n} zasoby", "many": "{n} zasobów"}}
  ],
  "entries": {
    "Save As...": "Zapisz jako…",
    "No projects available": "Brak projektów"
  }
}
```

* `entries` — para „tekst angielski → tłumaczenie”.
* `plurals` — wzorce liczebnikowe: `en_other` dopasowuje tekst po sformatowaniu,
  `forms` zawiera trzy polskie kategorie.
* `glyph_map` — mapowanie znaków spoza Latin-1 na kodepunkty obecne w atlasie
  (sekcja 5).

## 3. Wybór języka

* Pierwsze uruchomienie: język z `LC_ALL`, `LC_MESSAGES`, `LANG`, `LANGUAGE`
  i `locale.getlocale()`; polski dla `pl_*`, inaczej angielski.
* Wybór zapisywany w `/persist/app/l10n/language` (konfiguracja użytkownika).
* Menu **Język** / **Language** zawiera języki z `languages.json`; zmiana
  pokazuje okno z informacją o restarcie i przyciskiem „Uruchom ponownie”.
* Testowo: `RTX_REMIX_LANGUAGE=pl` lub `RTX_REMIX_LANGUAGE=en`.

## 4. Dodawanie kolejnego języka

Bez zmian w kodzie:

```bash
tools/l10n/new_language.py --code de --name Deutsch --locale de_DE
# przetłumacz .data/l10n/missing-de.txt i uzupełnij data/l10n/de.json
tools/l10n/build_catalog.py --check
```

## 5. Unicode: analiza atlasu czcionek i rozwiązanie

### 5.1. Co pokazała analiza Kit 110

* `libomni.ui.so` wywołuje `ImFontAtlas::AddFontFromFileTTF(..., ranges)` —
  zakresy są przekazywane z zamkniętej biblioteki, nie z ustawień Kitu.
* `omni::ui::IGlyphManager` (publiczny interfejs) służy do rejestrowania
  **glifów-ikon SVG**, nie do rozszerzania zakresów znaków.
* `/app/font/customRegionFiles` i `/app/font/useJapaneseRegion` są obsługiwane
  przez wtyczkę `omni.ui.glyphmanager.plugin`, ale dotyczą dodatkowej czcionki
  CJK; w testach (region z polskimi znakami, `useJapaneseRegion=1`,
  `japaneseFontPath` ustawiony na NVIDIA Sans) polskie znaki nadal były rysowane
  jako „?” — mechanizm nie obejmuje czcionek stylu ani czcionki domyślnej.
* Nie ma publicznego API Pythona/C++ do ustawienia zakresów glifów ani font
  fallback dla tekstu `omni.ui`.

Wniosek: w tej wersji Kit rozszerzenie zakresu Unicode wymaga zmiany w
zamkniętym `libomni.ui.so`. To realna blokada, nie brak wiedzy.

### 5.2. Rozwiązanie tymczasowe (bez utraty Unicode w danych)

`tools/l10n/patch_fonts.py` tworzy **lokalne** kopie czcionek NVIDIA Sans z
dodatkowymi wpisami `cmap` dla kodepunktów 0xA1–0xB1 (w zakresie atlasu),
wskazującymi istniejące glify. Warstwa lokalizacji podmienia znaki wyłącznie na
czas rysowania (`to_display`) i przywraca oryginały przy odczycie
(`from_display`); przechowywany tekst zawsze zawiera prawidłowe znaki Unicode.

Zabezpieczenia:

* Jeśli wygenerowanych czcionek brak, mapowanie jest wyłączone i interfejs
  korzysta z czcionek oryginalnych (bez „§” — z „?”), z ostrzeżeniem w logu.
* `RTX_REMIX_ORIGINAL_FONTS=1` wymusza czcionki oryginalne.
* `RTX_REMIX_DISABLE_LOCALIZED_FONTS=1` wyłącza całe mapowanie.

### 5.3. Licencja czcionek

Czcionki NVIDIA Sans pochodzą z instalacji RTX Remix Toolkit. Nie znaleziono
odrębnej licencji zezwalającej na redystrybucję zmodyfikowanych kopii, dlatego
**nie są częścią repozytorium**: `patch_fonts.py` generuje je lokalnie w
`.data/l10n/fonts` (poza źródłami) z plików dostarczonych przez aplikację.
Użytkownik musi posiadać legalną instalację RTX Remix. W razie uzyskania zgody
NVIDIA można przenieść czcionki do repozytorium bez zmian w kodzie.

### 5.4. Droga do natywnego rozwiązania

Gdy NVIDIA udostępni zakresy glifów (lub otworzy fragment `libomni.ui.so`),
wystarczy usunąć `glyph_map` z katalogów, wyłączyć `patch_fonts.py` i wpisywać
teksty bez mapowania — warstwa tłumaczeń nie wymaga wtedy zmian.

## 6. Narzędzia

| Narzędzie | Zadanie |
| --- | --- |
| `tools/l10n/extract_strings.py` | wyszukiwanie tekstów UI w kodzie (AST + metadane) |
| `tools/l10n/build_catalog.py` | scalanie tłumaczeń, walidacja placeholderów, zapis katalogu |
| `tools/l10n/audit.py` | braki, wpisy zbędne, placeholdery, liczebniki, pokrycie |
| `tools/l10n/patch_fonts.py` | lokalne czcionki z polskimi glifami |
| `tools/l10n/new_language.py` | dodanie języka (katalog + lista tekstów) |

Aktualizacja po synchronizacji z NVIDIA:

```bash
tools/l10n/extract_strings.py --framework --write   # nowy en.json
tools/l10n/audit.py --json docs/lokalizacja-audyt.json
tools/l10n/build_catalog.py                         # nowy pl.json
```

## 7. Terminologia

| Angielski | Polski |
| --- | --- |
| Asset | Zasób |
| Mesh | Siatka |
| Texture | Tekstura |
| Material | Materiał |
| Shader | Shader |
| Rendering | Renderowanie |
| Renderer | Renderer |
| Scene | Scena |
| Stage | Scena USD |
| Layer | Warstwa |
| Viewport | Widok 3D |
| Wireframe | Siatka krawędziowa |
| Normal Map | Mapa normalnych |
| Roughness | Szorstkość |
| Metallic | Metaliczność |
| Ambient Occlusion | Okluzja otoczenia |
| Emission | Emisja |
| Ray Tracing | Śledzenie promieni |
| Path Tracing | Śledzenie ścieżek |
| Override | Nadpisanie |
| Capture | Przechwycenie |
| Transform | Transformacja |
| Gizmo | Manipulator |
| Bounding Box | Obwiednia |
| Frame Time | Czas renderowania klatki |

Nazwy technologii pozostają w oryginale: RTX Remix, NVIDIA Omniverse, OpenUSD,
Hydra, Storm, HdRemix, Vulkan, DirectX, DLSS, PBR, ComfyUI, FBX, glTF, USD,
REST API, MCP.

## 8. Wyniki

* Katalog źródłowy: **1575** unikalnych tekstów (RTX Remix + Kit).
* Przetłumaczone: **1575 (100,0 %)**.
* 0 błędów placeholderów, 0 błędów liczebników.
* Testy jednostkowe rozszerzenia: **18/18** (`test_catalog.py`, `test_ui_hook.py`).
* Testy istniejące: `lightspeed.trex.viewports.shared.widget` 63/63.
* Test integracyjny `tools/tests/l10n_test.py`: glify (18 znaków), etykiety,
  podpowiedzi, pola edytowalne, ścieżki z polskimi znakami i spacjami,
  zapis/odczyt projektu, eksport, pliki tekstowe — **PASS**.
* Zrzuty: `docs/zrzut-pl.png`, `docs/zrzut-en.png`.
* REST `:8011` → `"OK"`; MCP `:18014` → 35 narzędzi (w trybie PL).

## 9. Znane ograniczenia

1. **Natywne zakresy Unicode** — niedostępne w Kit 110 (zamknięty
   `libomni.ui.so`); stosowane jest opisane wyżej mapowanie glifów. Wymaga ono
   uruchamiania przez `tools/run-toolkit.sh` (dodaje `--/app/font/file` z
   wygenerowaną czcionką, bo atlas powstaje przed startem rozszerzeń).
2. **Font domyślny** — czcionka `/app/font/file` musi być ustawiona argumentem
   startowym; ustawienie jej w `on_startup` nie przebudowuje gotowego atlasu.
   Dlatego launcher przekazuje ścieżkę do wygenerowanej czcionki.
3. **Teksty rysowane poza `omni.ui`** — niektóre etykiety rysowane bezpośrednio
   przez ImGui w rozszerzeniach Kitu (np. fragmenty profilera) mogą pozostać
   angielskie.
4. **Zmiana języka** wymaga restartu; aplikacja informuje o tym i oferuje
   ponowne uruchomienie.
