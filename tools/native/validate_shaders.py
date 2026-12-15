#!/usr/bin/env python3
"""Waliduje SPIR-V osadzony w wygenerowanych naglowkach shaderow (spirv-val).

Upstreamowy compile_shaders.py przyjmuje argument -spirvval, ale go nie uzywa,
wiec walidacja jest osobnym krokiem buildu (audyt K5).

Uzycie: validate_shaders.py <spirv-val> <katalog z naglowkami> [--target-env vulkan1.3]
Kod wyjscia 0 = wszystkie moduly poprawne.
"""
import argparse
import concurrent.futures
import os
import pathlib
import re
import struct
import subprocess
import sys
import tempfile

ARRAY_RE = re.compile(r"(?:const\s+)?uint32_t\s+(\w+)\s*\[\s*\]\s*=\s*\{(.*?)\}", re.S)
WORD_RE = re.compile(r"0x[0-9a-fA-F]+|\d+")
SPIRV_MAGIC = 0x07230203


def modules(header: pathlib.Path):
    text = header.read_text(errors="replace")
    for match in ARRAY_RE.finditer(text):
        words = [int(w, 0) for w in WORD_RE.findall(match.group(2))]
        if words and words[0] == SPIRV_MAGIC:
            yield match.group(1), words


def validate(spirv_val, target_env, name, words, tmpdir):
    path = os.path.join(tmpdir, f"{name}.spv")
    with open(path, "wb") as handle:
        handle.write(struct.pack(f"<{len(words)}I", *words))
    proc = subprocess.run(
        [spirv_val, "--target-env", target_env, "--scalar-block-layout", path],
        capture_output=True, text=True,
    )
    return name, proc.returncode, (proc.stdout + proc.stderr).strip()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("spirv_val")
    parser.add_argument("headers", nargs="+")
    parser.add_argument("--target-env", default="vulkan1.3")
    args = parser.parse_args()
    jobs = []
    for root in args.headers:
        jobs += [(n, w) for h in sorted(pathlib.Path(root).rglob("*.h")) for n, w in modules(h)]
    failures = []
    with tempfile.TemporaryDirectory() as tmpdir, concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        for name, rc, out in pool.map(lambda j: validate(args.spirv_val, args.target_env, j[0], j[1], tmpdir), jobs):
            if rc != 0:
                failures.append((name, out))
    for name, out in failures:
        print(f"FAIL {name}\n  " + "\n  ".join(out.splitlines()[:6]))
    print(f"SPIR-V: {len(jobs)} modulow, {len(failures)} bledow walidacji ({args.target_env})")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
