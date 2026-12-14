#!/usr/bin/env python3
"""Generuje deklaracje interfejsow COM D3D9 z naglowka Wine (LGPL) na potrzeby
natywnej kompilacji. Nie kopiuje implementacji — tylko sygnatury metod, ktore
i tak pochodza z publicznej specyfikacji Direct3D 9.
"""
import pathlib, re, sys

SOURCE = pathlib.Path("/usr/include/wine/wine/windows/d3d9.h")
OUTPUT = pathlib.Path(__file__).resolve().parents[2] / "sources/dxvk-remix/src/d3d9/d3d9_interfaces_linux.h"
WANTED = ["IDirect3DResource9","IDirect3DSurface9","IDirect3DBaseTexture9","IDirect3DTexture9",
          "IDirect3DCubeTexture9","IDirect3DVolumeTexture9","IDirect3DVolume9","IDirect3DVertexBuffer9",
          "IDirect3DIndexBuffer9","IDirect3DVertexDeclaration9","IDirect3DVertexShader9",
          "IDirect3DPixelShader9","IDirect3DStateBlock9","IDirect3DQuery9","IDirect3DSwapChain9","IDirect3DDevice9","IDirect3DDevice9Ex","IDirect3D9","IDirect3D9Ex","IDirect3DSwapChain9Ex"]

def clean_args(args: str) -> str:
    args = args.replace("THIS_", "").replace("THIS", "")
    args = re.sub(r"\b(_In_|_Out_|_Inout_|_In_opt_|_Out_opt_)\b", "", args)
    args = re.sub(r"\s+", " ", args).strip().strip(",").strip()
    return args

def main() -> int:
    if not SOURCE.exists():
        print(f"Brak {SOURCE}", file=sys.stderr); return 1
    src = SOURCE.read_text(errors="ignore")
    blocks = {}
    for m in re.finditer(r"DECLARE_INTERFACE_?\((I[A-Za-z0-9_]+)\s*(?:,\s*(I[A-Za-z0-9_]+))?\)\s*\{(.*?)\n\};", src, re.S):
        name, base, body = m.group(1), m.group(2), m.group(3)
        methods = []
        for mm in re.finditer(r"STDMETHOD_?\(([^)]*)\)\s*\((.*?)\)\s*PURE;", body, re.S):
            head, args = mm.group(1), mm.group(2)
            if "," in head:
                ret, mname = [x.strip() for x in head.split(",", 1)]
            else:
                ret, mname = "HRESULT", head.strip()
            methods.append((ret, mname, clean_args(args)))
        blocks[name] = (base, methods)

    out = ["/*",
           "* Interfejsy COM D3D9 wygenerowane z naglowka Wine (same sygnatury).",
           "* Plik generowany skryptem tools/native/gen_d3d9_interfaces.py.",
           "* Implementacja COM/D3D9 pozostaje w warstwie Windows.",
           "*/",
           "#pragma once", "#ifndef _WIN32", "", '#include "d3d9_linux_types.h"',
           '#include "../util/com/com_linux.h"', ""]
    for name in WANTED:
        out.append(f"struct {name};")
    out.append("")
    emitted = 0
    for name in WANTED:
        if name not in blocks:
            continue
        base, methods = blocks[name]
        base = base if base in WANTED or base == "IUnknown" else "IUnknown"
        out.append(f"struct {name} : {base} {{")
        for ret, mname, args in methods:
            if mname in ("QueryInterface", "AddRef", "Release"):
                continue
            out.append(f"  virtual {ret} STDMETHODCALLTYPE {mname}({args}) = 0;")
        out.append("};")
        out.append("")
        emitted += 1
    out.append("#endif // !_WIN32")
    OUTPUT.write_text("\n".join(out) + "\n")
    print(f"Zapisano {OUTPUT} ({emitted} interfejsow)")
    return 0

if __name__ == "__main__":
    sys.exit(main())
