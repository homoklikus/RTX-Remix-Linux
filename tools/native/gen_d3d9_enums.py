#!/usr/bin/env python3
"""Generuje naglowki typow D3D9 dla Linuksa z naglowkow mingw-w64.

Wynik: sources/dxvk-remix/src/d3d9/d3d9_enums_linux.h
       sources/dxvk-remix/src/d3d9/d3d9_extra_linux.h
Wartosci sa identyczne z Windows SDK (mingw-w64 jest z nim zgodny).
"""
import pathlib, re, sys

HEADERS = [pathlib.Path("/usr/share/mingw-w64/include/d3d9types.h"),
           pathlib.Path("/usr/share/mingw-w64/include/d3d9caps.h"),
           pathlib.Path("/usr/share/mingw-w64/include/d3d9.h")]
ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "sources/dxvk-remix/src/d3d9"

ENUMS = ["D3DFORMAT","D3DRENDERSTATETYPE","D3DTEXTURESTAGESTATETYPE","D3DSAMPLERSTATETYPE",
         "D3DBLEND","D3DBLENDOP","D3DCMPFUNC","D3DCULL","D3DFILLMODE","D3DSHADEMODE",
         "D3DSTENCILOP","D3DTEXTUREFILTERTYPE","D3DTEXTUREADDRESS","D3DPRIMITIVETYPE",
         "D3DDECLTYPE","D3DDECLUSAGE","D3DDECLMETHOD","D3DTRANSFORMSTATETYPE",
         "D3DMULTISAMPLE_TYPE","D3DPOOL","D3DLIGHTTYPE","D3DFOGMODE","D3DSWAPEFFECT",
         "D3DBACKBUFFER_TYPE","D3DRESOURCETYPE","D3DQUERYTYPE","D3DDEVTYPE",
         "D3DSCANLINEORDERING","D3DTEXTUREOP","D3DZBUFFERTYPE","D3DCUBEMAP_FACES",
         "D3DBASISTYPE","D3DDEGREETYPE","D3DCOMPOSERECTSOP","D3DSTATEBLOCKTYPE","D3DDISPLAYROTATION"]
STRUCTS = ["D3DVSHADERCAPS2_0","D3DPSHADERCAPS2_0","D3DCAPS9","D3DRECTPATCH_INFO","D3DTRIPATCH_INFO",
           "D3DADAPTER_IDENTIFIER9","D3DSURFACE_DESC","D3DLOCKED_RECT","D3DVOLUME_DESC","D3DLOCKED_BOX",
           "D3DINDEXBUFFER_DESC","D3DVERTEXBUFFER_DESC","D3DRASTER_STATUS","D3DDEVICE_CREATION_PARAMETERS",
           "D3DCLIPSTATUS9","D3DGAMMARAMP","D3DPRESENTSTATS","D3DDISPLAYMODEFILTER"]

def find(pattern):
    for header in HEADERS:
        if not header.exists():
            continue
        m = re.search(pattern, header.read_text(errors="ignore"), re.S)
        if m:
            body = re.sub(r"/\*.*?\*/", "", m.group(1), flags=re.S)
            return re.sub(r"//[^\n]*", "", body)
    return None

def main() -> int:
    if not HEADERS[0].exists():
        print("Brak naglowkow mingw-w64 (d3d9types.h)", file=sys.stderr)
        return 1
    enums, structs = [], []
    for name in ENUMS:
        body = find(r"typedef\s+enum\s+_?" + name + r"\s*\{(.*?)\}\s*" + name + r"\s*;")
        if body is not None:
            enums.append(f"enum {name} {{{body}}};")
    for name in STRUCTS:
        body = find(r"typedef\s+struct\s+_?" + name + r"\s*\{(.*?)\}\s*" + name + r"\s*;")
        if body is not None:
            structs.append(f"struct {name} {{{body}}};")
    macros = []
    for header in HEADERS:
        if not header.exists():
            continue
        for line in header.read_text(errors="ignore").splitlines():
            m = re.match(r"#define\s+(D3D[A-Z0-9_]+)\s+(.+?)\s*$", line)
            if not m:
                continue
            name, value = m.group(1), m.group(2)
            if value.endswith("\\") or value.startswith("(") or name in ("D3DTS_WORLDMATRIX",):
                continue
            macros.append((name, value))

    (OUT / "d3d9_enums_linux.h").write_text(
        "/* Enumeracje D3D9 wygenerowane z mingw-w64. Plik generowany skryptem. */\n"
        "#pragma once\n#ifndef _WIN32\n#include <cstdint>\n\n"
        + "\n".join(enums) + "\n\n"
        + "\n".join(f"#ifndef {n}\n#define {n} {v}\n#endif" for n, v in macros)
        + "\n\n#endif // !_WIN32\n")
    (OUT / "d3d9_extra_linux.h").write_text(
        "/* Dodatkowe typy D3D9 wygenerowane z mingw-w64. Plik generowany skryptem. */\n"
        "#pragma once\n#ifndef _WIN32\n#include <cstdint>\n#include \"d3d9_enums_linux.h\"\n"
        "#include \"../util/com/com_linux.h\"\n#ifndef MAX_DEVICE_IDENTIFIER_STRING\n#define MAX_DEVICE_IDENTIFIER_STRING 512\n#endif\n\n"
        + "\n".join(structs) + "\n\n#endif // !_WIN32\n")
    print(f"Zapisano {len(enums)} enumeracji, {len(structs)} struktur, {len(macros)} makr")
    return 0

if __name__ == "__main__":
    sys.exit(main())
