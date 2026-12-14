#!/usr/bin/env python3
"""Osadza plik czcionki jako tablice C (format oczekiwany przez dxvk_imgui).

Nazwa symbolu: ___<basename bez rozszerzenia>.
"""
import pathlib, sys

def main() -> int:
    if len(sys.argv) != 3:
        print("uzycie: embed_font.py <plik.ttf> <wyjscie.h>", file=sys.stderr)
        return 2
    src, dst = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
    data = src.read_bytes()
    name = "___" + dst.name.replace(".ttf.h", "").replace(".h", "").replace(".", "_")
    dst.parent.mkdir(parents=True, exist_ok=True)
    with dst.open("w") as out:
        out.write(f"// Osadzona czcionka: {src.name}\n#pragma once\n")
        out.write(f"static unsigned char {name}[] = {{\n")
        for i in range(0, len(data), 24):
            out.write("  " + ",".join(str(b) for b in data[i:i+24]) + ",\n")
        out.write("};\n")
    print(f"{dst} ({len(data)} B, {name})")
    return 0

if __name__ == "__main__":
    sys.exit(main())
