#!/usr/bin/env python3
"""Benchmarki natywnego renderera RTX Remix (offscreen) dla etapu VI.

Tryby: bez odszumiania (raw), NRD, DLSS SR, DLSS RR oraz wpis statusu DLSS FG
(framework generowania klatek nie jest podlaczony do sciezki prezentacji na
Linuksie; nie raportujemy fikcyjnych klatek generowanych). Rozdzielczosci:
720p, 1080p, 1440p, 4K. Dla kazdego przebiegu zapisuje obraz PNG, log,
metryki klatek (mean/p50/p95/p99/min/max), GPU (nvidia-smi), RAM procesu i VRAM.

Uzycie:
    python3 tools/native/run_stage6_benchmarks.py [--out DIR]
        [--summary-json PLIK] [--summary-md PLIK] [--resolutions 720p,1080p,...]
        [--modes raw,nrd,dlss_sr,dlss_rr]
"""

from __future__ import annotations

import argparse
import csv
import hashlib
import json
import os
import pathlib
import shutil
import statistics
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
DEFAULT_BIN = ROOT / ".data/native/dxvk-core/remix_offscreen_render"
DEFAULT_OUT = ROOT / ".data/native/tests/stage6-benchmarks"

RESOLUTIONS = {
    "720p": (1280, 720),
    "1080p": (1920, 1080),
    "1440p": (2560, 1440),
    "4K": (3840, 2160),
}

# (tryb, zmienne srodowiskowe, opis)
MODES = {
    "raw": (
        {"RTX_DLSS_PRESET": "0", "DXVK_USE_DENOISER": "0"},
        "Bez odszumiania i bez skalowania (NRD/DLSS wylaczone)",
    ),
    "nrd": (
        {"RTX_DLSS_PRESET": "0", "DXVK_USE_DENOISER": "1"},
        "Natywny NRD, bez DLSS",
    ),
    "dlss_sr": (
        {"RTX_DLSS_PRESET": "1", "DXVK_RAY_RECONSTRUCTION": "0", "DXVK_USE_DENOISER": "1"},
        "NRD + natywny DLSS Super Resolution (bez Ray Reconstruction)",
    ),
    "dlss_rr": (
        {"RTX_DLSS_PRESET": "1", "DXVK_RAY_RECONSTRUCTION": "1"},
        "Natywny DLSS Ray Reconstruction",
    ),
}

FG_STATUS = {
    "available": False,
    "frames_generated": 0,
    "reason": (
        "NGX DLSS Frame Generation library loads on Linux, but frame-generation presentation "
        "is not integrated into the Hydra viewport/offscreen path; only rendered frames are reported."
    ),
}

# liczba klatek calkowitych / rozgrzewkowych na rozdzielczosc
# (klatki mierzone, rozgrzewka). Audyt W4: wczesniej 8-25 klatek, przez co
# p95 = p99 = max i wyniki byly sprzeczne (NRD szybszy niz raw). Domyslnie
# 300 mierzonych klatek po 30 klatkach rozgrzewki; zmiana: --frames/--warmup.
FRAME_PLAN = {
    "720p": (300, 30),
    "1080p": (300, 30),
    "1440p": (300, 30),
    "4K": (300, 30),
}

# Pomiar uznajemy za ograniczony przez GPU dopiero przy takim srednim
# wykorzystaniu GPU (nvidia-smi); nizsze oznacza narzut CPU/synchronizacji
# i taki przebieg jest oznaczany jako niemiarodajny dla porownania trybow.
GPU_BOUND_MIN_UTILIZATION = 80.0


def _find_dir(pattern: str) -> pathlib.Path | None:
    matches = sorted((ROOT / ".data").glob(pattern))
    return matches[0] if matches else None


def _base_env() -> dict[str, str]:
    env = dict(os.environ)
    usdlib = _find_dir("work/toolkit-build/linux-x86_64/release/extscache/omni.usd.libs-*/bin")
    pyplug = _find_dir("packman/chk/kit-kernel/*/kernel/plugins")
    parts = [str(p) for p in (pyplug, usdlib) if p is not None]
    if parts:
        existing = env.get("LD_LIBRARY_PATH", "")
        if existing:
            parts.append(existing)
        env["LD_LIBRARY_PATH"] = ":".join(parts)
    env.setdefault("VK_ICD_FILENAMES", "/usr/share/vulkan/icd.d/nvidia_icd.json")
    env["RTX_ENABLE_ASYNC_COMPILATION"] = "0"
    return env


def _run_text(cmd: list[str], timeout: float = 5.0) -> str:
    try:
        result = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, check=False)
        return result.stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return ""


def gpu_info() -> dict:
    if not shutil.which("nvidia-smi"):
        return {"available": False, "name": "Not detected", "driver": "unknown", "memory_total_mib": 0}
    text = _run_text([
        "nvidia-smi", "--query-gpu=name,driver_version,memory.total",
        "--format=csv,noheader,nounits", "-i", "0",
    ])
    if not text:
        return {"available": False, "name": "Not detected", "driver": "unknown", "memory_total_mib": 0}
    parts = [part.strip() for part in text.splitlines()[0].split(",")]
    try:
        total = int(float(parts[2])) if len(parts) > 2 else 0
    except ValueError:
        total = 0
    return {
        "available": True,
        "name": parts[0] if parts else "NVIDIA GPU",
        "driver": parts[1] if len(parts) > 1 else "unknown",
        "memory_total_mib": total,
    }


def gpu_sample() -> dict | None:
    if not shutil.which("nvidia-smi"):
        return None
    text = _run_text([
        "nvidia-smi",
        "--query-gpu=utilization.gpu,memory.used,temperature.gpu,power.draw",
        "--format=csv,noheader,nounits", "-i", "0",
    ])
    if not text:
        return None
    parts = [part.strip() for part in text.splitlines()[0].split(",")]
    if len(parts) < 2:
        return None

    def _float(value: str, default: float = 0.0) -> float:
        try:
            return float(value)
        except ValueError:
            return default

    return {
        "utilization_gpu": _float(parts[0]),
        "memory_used_mib": _float(parts[1]),
        "temperature_c": _float(parts[2]) if len(parts) > 2 else 0.0,
        "power_w": _float(parts[3]) if len(parts) > 3 else 0.0,
    }


def process_rss_kib(pid: int) -> tuple[int, int]:
    rss = 0
    hwm = 0
    try:
        for line in pathlib.Path(f"/proc/{pid}/status").read_text(encoding="utf-8").splitlines():
            if line.startswith("VmRSS:"):
                rss = int(line.split()[1])
            elif line.startswith("VmHWM:"):
                hwm = int(line.split()[1])
    except (OSError, ValueError, IndexError):
        pass
    return rss, hwm


def run_one(binary: pathlib.Path, mode: str, res_name: str, out_dir: pathlib.Path) -> dict:
    width, height = RESOLUTIONS[res_name]
    frames, warmup = FRAME_PLAN[res_name]
    mode_env, mode_desc = MODES[mode]
    workdir = out_dir / "work" / f"{mode}_{res_name}"
    (workdir / "rtx-remix" / "captures").mkdir(parents=True, exist_ok=True)
    sky_src = ROOT / "rtx-remix/captures/sky_gradient.dds"
    if sky_src.is_file():
        shutil.copy2(sky_src, workdir / "rtx-remix/captures/sky_gradient.dds")

    image_path = out_dir / "images" / f"{mode}_{res_name}.png"
    image_path.parent.mkdir(parents=True, exist_ok=True)
    log_path = out_dir / "logs" / f"{mode}_{res_name}.log"
    log_path.parent.mkdir(parents=True, exist_ok=True)

    env = _base_env()
    env.update(mode_env)
    cmd = [
        str(binary), str(width), str(height), str(frames), str(image_path),
        "domyslna", "domyslne", "--warmup", str(warmup),
    ]
    baseline = gpu_sample()
    baseline_mem = baseline["memory_used_mib"] if baseline else 0.0

    start = time.monotonic()
    with open(log_path, "wb") as log_file:
        proc = subprocess.Popen(cmd, cwd=workdir, env=env, stdout=log_file, stderr=subprocess.STDOUT)
        peak_rss = peak_hwm = 0
        gpu_samples: list[dict] = []
        timed_out = False
        next_gpu_sample = 0.0
        while proc.poll() is None:
            now = time.monotonic()
            if now - start > 600:
                timed_out = True
                proc.kill()
                break
            rss, hwm = process_rss_kib(proc.pid)
            peak_rss = max(peak_rss, rss)
            peak_hwm = max(peak_hwm, hwm)
            if now >= next_gpu_sample:
                sample = gpu_sample()
                if sample:
                    gpu_samples.append(sample)
                next_gpu_sample = now + 0.15
            time.sleep(0.03)
        rc = proc.wait()
    wall_seconds = time.monotonic() - start

    log_text = log_path.read_text(encoding="utf-8", errors="replace")
    bench = None
    for line in reversed(log_text.splitlines()):
        if line.startswith("BENCHMARK_JSON "):
            try:
                bench = json.loads(line[len("BENCHMARK_JSON "):])
            except json.JSONDecodeError:
                pass
            break

    dxvk_log = workdir / "rtx-remix" / "logs" / "remix-dxvk.log"
    if dxvk_log.is_file():
        shutil.copy2(dxvk_log, log_path.with_suffix(".dxvk.log"))

    record: dict = {
        "mode": mode,
        "mode_description": mode_desc,
        "resolution": res_name,
        "width": width,
        "height": height,
        "env": mode_env,
        "command": cmd,
        "workdir": str(workdir),
        "log": str(log_path),
        "image": str(image_path),
        "image_sha256": hashlib.sha256(image_path.read_bytes()).hexdigest() if image_path.is_file() else None,
        "returncode": rc,
        "timed_out": timed_out,
        "wall_seconds": round(wall_seconds, 3),
        "frames_total": frames,
        "warmup_frames": warmup,
        "frames_rendered": bench.get("frames_rendered") if bench else 0,
        "frames_generated": 0,
        "rendered_frames_only": True,
        "benchmark": bench,
        # Przebieg porownywalny tylko, gdy GPU bylo wysycone (audyt W4).
        "gpu_bound": bool(gpu_samples) and statistics.fmean(
            smp["utilization_gpu"] for smp in gpu_samples) >= GPU_BOUND_MIN_UTILIZATION,
        "process": {
            "peak_rss_mib": round(max(peak_rss, peak_hwm) / 1024.0, 1),
            "peak_vmhwm_mib": round(peak_hwm / 1024.0, 1),
        },
        "gpu": {
            "baseline_memory_used_mib": round(baseline_mem, 1),
            "peak_memory_used_mib": round(max((s["memory_used_mib"] for s in gpu_samples), default=baseline_mem), 1),
            "peak_memory_delta_mib": round(
                max((s["memory_used_mib"] for s in gpu_samples), default=baseline_mem) - baseline_mem, 1
            ),
            "avg_utilization_gpu": round(statistics.fmean(s["utilization_gpu"] for s in gpu_samples), 1)
            if gpu_samples else 0.0,
            "max_utilization_gpu": round(max((s["utilization_gpu"] for s in gpu_samples), default=0.0), 1),
            "max_temperature_c": round(max((s["temperature_c"] for s in gpu_samples), default=0.0), 1),
            "avg_power_w": round(statistics.fmean(s["power_w"] for s in gpu_samples), 1) if gpu_samples else 0.0,
            "max_power_w": round(max((s["power_w"] for s in gpu_samples), default=0.0), 1),
            "samples": len(gpu_samples),
        },
        "evidence": {
            "ngx_initialized": "Native Linux NGX initialized" in log_text,
            "nrd_loaded": "NRD loaded from" in log_text,
            "ray_reconstruction_dispatch": "Ray Reconstruction dispatch active" in log_text,
            "runtime_shutdown": ("Native RTX runtime shut down" in log_text
                                 or "Natywny runtime RTX zamkniety" in log_text),
        },
    }
    return record


def _aggregate(results: list[dict]) -> list[dict]:
    """Mediana metryk po powtorzeniach dla kazdej pary (rozdzielczosc, tryb)."""
    groups: dict[tuple[str, str], list[dict]] = {}
    order: list[tuple[str, str]] = []
    for item in results:
        key = (item["resolution"], item["mode"])
        if key not in groups:
            groups[key] = []
            order.append(key)
        groups[key].append(item)
    aggregated = []
    for key in order:
        items = groups[key]
        first = items[0]
        benches = [item.get("benchmark") or {} for item in items]

        def med(values: list[float]) -> float:
            return float(statistics.median(values)) if values else 0.0

        aggregated.append({
            "mode": first["mode"],
            "mode_description": first["mode_description"],
            "resolution": first["resolution"],
            "width": first["width"],
            "height": first["height"],
            "repeats": len(items),
            "frames_rendered": int(med([float(b.get("frames_rendered", 0)) for b in benches])),
            "frames_generated": 0,
            "fps": med([float(b.get("fps", 0.0)) for b in benches]),
            "mean_ms": med([float(b.get("mean_ms", 0.0)) for b in benches]),
            "median_ms": med([float(b.get("median_ms", 0.0)) for b in benches]),
            "p95_ms": med([float(b.get("p95_ms", 0.0)) for b in benches]),
            "p99_ms": med([float(b.get("p99_ms", 0.0)) for b in benches]),
            "max_ms": med([float(b.get("max_ms", 0.0)) for b in benches]),
            "total_ms": med([float(b.get("total_ms", 0.0)) for b in benches]),
            "wall_seconds": med([float(item["wall_seconds"]) for item in items]),
            "peak_rss_mib": med([float(item["process"]["peak_rss_mib"]) for item in items]),
            "gpu_avg_util": med([float(item["gpu"]["avg_utilization_gpu"]) for item in items]),
            "gpu_max_util": med([float(item["gpu"]["max_utilization_gpu"]) for item in items]),
            "gpu_peak_vram_mib": med([float(item["gpu"]["peak_memory_used_mib"]) for item in items]),
            "gpu_vram_delta_mib": med([float(item["gpu"]["peak_memory_delta_mib"]) for item in items]),
            "gpu_avg_power_w": med([float(item["gpu"]["avg_power_w"]) for item in items]),
            "gpu_bound": all(item.get("gpu_bound", False) for item in items),
            "image": first.get("image"),
            "image_sha256": first.get("image_sha256"),
        })
    return aggregated


def write_outputs(results: list[dict], out_dir: pathlib.Path, metadata: dict,
                  summary_json: pathlib.Path | None, summary_md: pathlib.Path | None) -> None:
    aggregated = _aggregate(results)
    payload = {
        "stage": "VI",
        "metadata": metadata,
        "fg": FG_STATUS,
        "aggregated": aggregated,
        "results": results,
    }
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "results.json").write_text(json.dumps(payload, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    if summary_json:
        summary_json.parent.mkdir(parents=True, exist_ok=True)
        summary_json.write_text(json.dumps(payload, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    columns = [
        "resolution", "mode", "width", "height", "repeats", "frames_rendered", "frames_generated",
        "fps", "mean_ms", "median_ms", "p95_ms", "p99_ms", "max_ms", "total_ms",
        "wall_seconds", "peak_rss_mib", "gpu_avg_util", "gpu_max_util",
        "gpu_peak_vram_mib", "gpu_vram_delta_mib", "gpu_avg_power_w", "image_sha256",
    ]
    raw_columns = ["repeat"] + columns
    with (out_dir / "results.csv").open("w", newline="", encoding="utf-8") as handle:
        writer = csv.DictWriter(handle, fieldnames=raw_columns)
        writer.writeheader()
        for item in results:
            bench = item.get("benchmark") or {}
            gpu = item.get("gpu", {})
            writer.writerow({
                "repeat": item.get("repeat", 0),
                "resolution": item["resolution"],
                "mode": item["mode"],
                "width": item["width"],
                "height": item["height"],
                "repeats": 1,
                "frames_rendered": item["frames_rendered"],
                "frames_generated": item["frames_generated"],
                "fps": f"{bench.get('fps', 0.0):.3f}",
                "mean_ms": f"{bench.get('mean_ms', 0.0):.4f}",
                "median_ms": f"{bench.get('median_ms', 0.0):.4f}",
                "p95_ms": f"{bench.get('p95_ms', 0.0):.4f}",
                "p99_ms": f"{bench.get('p99_ms', 0.0):.4f}",
                "max_ms": f"{bench.get('max_ms', 0.0):.4f}",
                "total_ms": f"{bench.get('total_ms', 0.0):.4f}",
                "wall_seconds": f"{item['wall_seconds']:.3f}",
                "peak_rss_mib": f"{item['process']['peak_rss_mib']:.1f}",
                "gpu_avg_util": f"{gpu.get('avg_utilization_gpu', 0.0):.1f}",
                "gpu_max_util": f"{gpu.get('max_utilization_gpu', 0.0):.1f}",
                "gpu_peak_vram_mib": f"{gpu.get('peak_memory_used_mib', 0.0):.1f}",
                "gpu_vram_delta_mib": f"{gpu.get('peak_memory_delta_mib', 0.0):.1f}",
                "gpu_avg_power_w": f"{gpu.get('avg_power_w', 0.0):.1f}",
                "image_sha256": item.get("image_sha256") or "",
            })
    with (out_dir / "summary.csv").open("w", newline="", encoding="utf-8") as handle:
        writer = csv.DictWriter(handle, fieldnames=columns)
        writer.writeheader()
        for item in aggregated:
            writer.writerow({
                "resolution": item["resolution"], "mode": item["mode"],
                "width": item["width"], "height": item["height"], "repeats": item["repeats"],
                "frames_rendered": item["frames_rendered"], "frames_generated": 0,
                "fps": f"{item['fps']:.3f}", "mean_ms": f"{item['mean_ms']:.4f}",
                "median_ms": f"{item['median_ms']:.4f}", "p95_ms": f"{item['p95_ms']:.4f}",
                "p99_ms": f"{item['p99_ms']:.4f}", "max_ms": f"{item['max_ms']:.4f}",
                "total_ms": f"{item['total_ms']:.4f}", "wall_seconds": f"{item['wall_seconds']:.3f}",
                "peak_rss_mib": f"{item['peak_rss_mib']:.1f}",
                "gpu_avg_util": f"{item['gpu_avg_util']:.1f}",
                "gpu_max_util": f"{item['gpu_max_util']:.1f}",
                "gpu_peak_vram_mib": f"{item['gpu_peak_vram_mib']:.1f}",
                "gpu_vram_delta_mib": f"{item['gpu_vram_delta_mib']:.1f}",
                "gpu_avg_power_w": f"{item['gpu_avg_power_w']:.1f}",
                "image_sha256": item.get("image_sha256") or "",
            })

    lines = [
        "# Benchmarki natywnego RTX Remix — etap VI",
        "",
        f"GPU: {metadata['gpu']['name']} (sterownik {metadata['gpu']['driver']}, "
        f"{metadata['gpu']['memory_total_mib']} MiB).",
        f"Powtórzenia: {metadata['repeats']} na kombinację; w tabeli mediana metryk z powtórzeń, "
        "w JSON/CSV surowe przebiegi (`results`) oraz agregacja (`aggregated`).",
        "Liczba klatek: wyłącznie klatki wyrenderowane (`frames_rendered`); "
        "`frames_generated=0` (FG nie jest podłączone do prezentacji na Linuksie).",
        "",
        f"Pomiar porównywalny między trybami tylko przy wysyceniu GPU (średnio ≥ {metadata['gpu_bound_min_utilization']:.0f}%); "
        "w przeciwnym razie kolumna „GPU-bound” = nie i czas klatki odzwierciedla narzut CPU/synchronizacji.",
        "",
        "| Rozdzielczość | Tryb | Klatki renderowane | FPS | Średnio ms | p50 ms | p95 ms | p99 ms | Maks. ms | GPU śr./maks. % | GPU-bound | VRAM szczyt (Δ) MiB | RSS szczyt MiB |",
        "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- | ---: | ---: |",
    ]
    for item in aggregated:
        lines.append(
            "| {res} | {mode} | {frames} | {fps:.2f} | {mean:.3f} | {p50:.3f} | {p95:.3f} | {p99:.3f} | {mx:.3f} | "
            "{gavg:.1f} / {gmax:.1f} | {bound} | {vram:.1f} ({delta:+.1f}) | {rss:.1f} |".format(
                bound="tak" if item.get("gpu_bound") else "nie",
                res=item["resolution"], mode=item["mode"], frames=item["frames_rendered"],
                fps=item["fps"], mean=item["mean_ms"], p50=item["median_ms"], p95=item["p95_ms"],
                p99=item["p99_ms"], mx=item["max_ms"],
                gavg=item["gpu_avg_util"], gmax=item["gpu_max_util"],
                vram=item["gpu_peak_vram_mib"], delta=item["gpu_vram_delta_mib"],
                rss=item["peak_rss_mib"],
            )
        )
    lines += [
        "",
        "## DLSS Frame Generation (FG)",
        "",
        f"Status: {'dostępny' if FG_STATUS['available'] else 'niedostępny w tej ścieżce'} — "
        f"{FG_STATUS['reason']}",
        f"Klatki wygenerowane: {FG_STATUS['frames_generated']} (nie raportujemy ich jako wyrenderowanych).",
        "",
        "## Pliki",
        "",
        f"- Obrazy: `{out_dir / 'images'}`",
        f"- Logi: `{out_dir / 'logs'}`",
        f"- Wyniki JSON/CSV: `{out_dir / 'results.json'}`, `{out_dir / 'results.csv'}`",
    ]
    out_dir.joinpath("summary.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    if summary_md:
        summary_md.parent.mkdir(parents=True, exist_ok=True)
        summary_md.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=pathlib.Path, default=DEFAULT_BIN)
    parser.add_argument("--out", type=pathlib.Path, default=DEFAULT_OUT)
    parser.add_argument("--resolutions", default="720p,1080p,1440p,4K")
    parser.add_argument("--modes", default="raw,nrd,dlss_sr,dlss_rr")
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--frames", type=int, default=None, help="klatki mierzone (nadpisuje FRAME_PLAN)")
    parser.add_argument("--warmup", type=int, default=None, help="klatki rozgrzewki (nadpisuje FRAME_PLAN)")
    parser.add_argument("--summary-json", type=pathlib.Path, default=None)
    parser.add_argument("--summary-md", type=pathlib.Path, default=None)
    args = parser.parse_args()

    if not args.bin.is_file():
        print(f"Brak renderera: {args.bin}", file=sys.stderr)
        return 2
    resolutions = [r.strip() for r in args.resolutions.split(",") if r.strip()]
    modes = [m.strip() for m in args.modes.split(",") if m.strip()]
    for res in resolutions:
        if res not in RESOLUTIONS:
            print(f"Nieznana rozdzielczosc: {res}", file=sys.stderr)
            return 2
    for mode in modes:
        if mode not in MODES:
            print(f"Nieznany tryb: {mode}", file=sys.stderr)
            return 2

    out_dir = args.out.resolve()
    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    if args.frames is not None or args.warmup is not None:
        for res in list(FRAME_PLAN):
            frames, warmup = FRAME_PLAN[res]
            FRAME_PLAN[res] = (args.frames or frames, args.warmup if args.warmup is not None else warmup)
    metadata = {
        "gpu_bound_min_utilization": GPU_BOUND_MIN_UTILIZATION,
        "gpu": gpu_info(),
        "binary": str(args.bin),
        "repeats": args.repeats,
        "started": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        "frame_plan": {res: {"frames_total": FRAME_PLAN[res][0], "warmup": FRAME_PLAN[res][1]}
                       for res in resolutions},
        "fg": FG_STATUS,
    }

    results: list[dict] = []
    for res in resolutions:
        for mode in modes:
            for repeat in range(args.repeats):
                print(f"== {res} {mode} (prob {repeat + 1}/{args.repeats})", flush=True)
                record = run_one(args.bin, mode, res, out_dir)
                record["repeat"] = repeat
                bench = record.get("benchmark")
                print(
                    f"   rc={record['returncode']} frames_rendered={record['frames_rendered']} "
                    f"fps={bench.get('fps', 0.0) if bench else 0.0:.2f} "
                    f"mean={bench.get('mean_ms', 0.0) if bench else 0.0:.3f} ms "
                    f"wall={record['wall_seconds']:.2f}s",
                    flush=True,
                )
                if record["returncode"] != 0 or not bench:
                    print(f"FAIL {mode} {res}; log: {record['log']}", file=sys.stderr)
                    tail = pathlib.Path(record["log"]).read_text(encoding="utf-8", errors="replace").splitlines()[-25:]
                    print("\n".join(tail), file=sys.stderr)
                    return 1
                results.append(record)

    write_outputs(results, out_dir, metadata, args.summary_json, args.summary_md)
    print(f"Gotowe: {out_dir / 'results.json'} ({len(results)} przebiegow)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
