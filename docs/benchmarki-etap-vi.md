# Benchmarki natywnego RTX Remix — etap VI

GPU: NVIDIA GeForce RTX 5090 (sterownik 620.70.10, 32607 MiB).
Powtórzenia: 3 na kombinację; w tabeli mediana metryk z powtórzeń, w JSON/CSV surowe przebiegi (`results`) oraz agregacja (`aggregated`).
Liczba klatek: wyłącznie klatki wyrenderowane (`frames_rendered`); `frames_generated=0` (FG nie jest podłączone do prezentacji na Linuksie).

| Rozdzielczość | Tryb | Klatki renderowane | FPS | Średnio ms | p50 ms | p95 ms | p99 ms | Maks. ms | GPU śr./maks. % | VRAM szczyt (Δ) MiB | RSS szczyt MiB |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 720p | raw | 25 | 204.58 | 4.888 | 4.945 | 5.036 | 5.167 | 5.167 | 52.9 / 64.0 | 9706.0 (+1521.0) | 2072.4 |
| 720p | nrd | 25 | 386.53 | 2.587 | 2.429 | 3.088 | 4.670 | 4.670 | 11.5 / 39.0 | 9060.0 (+2353.0) | 2332.6 |
| 720p | dlss_sr | 25 | 298.75 | 3.347 | 3.390 | 3.965 | 4.301 | 4.301 | 36.2 / 69.0 | 10252.0 (+2050.0) | 2371.7 |
| 720p | dlss_rr | 25 | 267.51 | 3.738 | 3.765 | 4.945 | 5.851 | 5.851 | 38.4 / 63.0 | 9917.0 (+1715.0) | 2101.0 |
| 1080p | raw | 20 | 133.95 | 7.465 | 7.405 | 8.024 | 9.260 | 9.260 | 56.9 / 72.0 | 10525.0 (+2323.0) | 2099.0 |
| 1080p | nrd | 20 | 127.62 | 7.836 | 7.564 | 8.576 | 9.965 | 9.965 | 48.4 / 93.0 | 10845.0 (+2643.0) | 2360.8 |
| 1080p | dlss_sr | 20 | 312.26 | 3.203 | 2.992 | 4.476 | 5.300 | 5.300 | 8.1 / 55.0 | 10631.0 (+2413.0) | 2398.3 |
| 1080p | dlss_rr | 20 | 141.07 | 7.089 | 7.163 | 7.350 | 9.314 | 9.314 | 56.4 / 85.0 | 10348.0 (+2130.0) | 2136.1 |
| 1440p | raw | 17 | 68.17 | 14.670 | 14.720 | 16.146 | 16.146 | 16.146 | 85.2 / 98.0 | 11357.0 (+3139.0) | 2141.2 |
| 1440p | nrd | 17 | 66.66 | 15.002 | 14.887 | 16.980 | 16.980 | 16.980 | 58.8 / 96.0 | 12015.0 (+3797.0) | 2405.1 |
| 1440p | dlss_sr | 17 | 145.88 | 6.855 | 6.551 | 9.354 | 9.354 | 9.354 | 42.3 / 73.0 | 11087.0 (+2869.0) | 2444.2 |
| 1440p | dlss_rr | 17 | 154.52 | 6.472 | 6.334 | 8.307 | 8.307 | 8.307 | 31.2 / 76.0 | 10555.0 (+2329.0) | 2169.6 |
| 4K | raw | 8 | 40.76 | 24.535 | 24.032 | 30.465 | 30.465 | 30.465 | 52.5 / 93.0 | 13164.0 (+4924.0) | 2391.4 |
| 4K | nrd | 8 | 37.61 | 26.591 | 25.815 | 35.591 | 35.591 | 35.591 | 38.6 / 96.0 | 14946.0 (+6712.0) | 2651.7 |
| 4K | dlss_sr | 8 | 102.55 | 9.751 | 8.281 | 18.977 | 18.977 | 18.977 | 23.9 / 32.0 | 11722.0 (+3488.0) | 2669.4 |
| 4K | dlss_rr | 8 | 94.50 | 10.582 | 9.076 | 20.437 | 20.437 | 20.437 | 30.9 / 55.0 | 11417.0 (+3183.0) | 2423.6 |

## DLSS Frame Generation (FG)

Status: niedostępny w tej ścieżce — NGX DLSS Frame Generation library loads on Linux, but frame-generation presentation is not integrated into the Hydra viewport/offscreen path; only rendered frames are reported.
Klatki wygenerowane: 0 (nie raportujemy ich jako wyrenderowanych).

## Pliki

- Obrazy: `<project root>/.data/native/tests/stage6-benchmarks/images`
- Logi: `<project root>/.data/native/tests/stage6-benchmarks/logs`
- Wyniki JSON/CSV: `<project root>/.data/native/tests/stage6-benchmarks/results.json`, `<project root>/.data/native/tests/stage6-benchmarks/results.csv`
