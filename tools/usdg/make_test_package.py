#!/usr/bin/env python3
"""Generuje testowy pakiet `.usdg` z siatką, materiałem PBR i teksturami.

Scena: sześcian z UV, materiał UsdPreviewSurface z mapami albedo, normalnej
i roughness (wynik PBRify). Plik `main.usda` oraz tekstury są pakowane do
kontenera `.usdg` za pomocą `pack_usdg.py` — format zgodny z oryginalnym
czytnikiem RTX Remix (`usdg.so`).

Użycie:
    python3 tools/usdg/make_test_package.py --textures .data/generated/pbrify-bricks \
        --output .data/generated/usdg/bricks.usdg
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from pack_usdg import pack  # noqa: E402

CUBE_HALF = 50.0


def _cube_mesh() -> str:
    """Zwraca definicję siatki sześcianu z UV i normalnymi."""
    h = CUBE_HALF
    faces = [
        ((-h, -h, h), (h, -h, h), (h, h, h), (-h, h, h), (0, 0, 1)),
        ((h, -h, -h), (-h, -h, -h), (-h, h, -h), (h, h, -h), (0, 0, -1)),
        ((h, -h, h), (h, -h, -h), (h, h, -h), (h, h, h), (1, 0, 0)),
        ((-h, -h, -h), (-h, -h, h), (-h, h, h), (-h, h, -h), (-1, 0, 0)),
        ((-h, h, h), (h, h, h), (h, h, -h), (-h, h, -h), (0, 1, 0)),
        ((-h, -h, -h), (h, -h, -h), (h, -h, h), (-h, -h, h), (0, -1, 0)),
    ]
    points, normals, uvs, counts, indices = [], [], [], [], []
    quad_uv = [(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0)]
    for corners in faces:
        base = len(points)
        points.extend(corners[:4])
        normals.extend([corners[4]] * 4)
        uvs.extend(quad_uv)
        counts.append(4)
        indices.extend([base, base + 1, base + 2, base + 3])

    def fmt(values):
        return "[" + ", ".join(values) + "]"

    point_list = fmt([f"({p[0]:g}, {p[1]:g}, {p[2]:g})" for p in points])
    normal_list = fmt([f"({n[0]:g}, {n[1]:g}, {n[2]:g})" for n in normals])
    uv_list = fmt([f"({u[0]:g}, {u[1]:g})" for u in uvs])
    return f"""        point3f[] points = {point_list}
        normal3f[] normals = {normal_list} (
            interpolation = "faceVarying"
        )
        texCoord2f[] primvars:st = {uv_list} (
            interpolation = "faceVarying"
        )
        int[] faceVertexCounts = {fmt([str(c) for c in counts])}
        int[] faceVertexIndices = {fmt([str(i) for i in indices])}
        uniform token subdivisionScheme = "none"
"""


def make_usda() -> str:
    """Zwraca treść warstwy main.usda (ścieżki tekstur są pakietowe)."""
    return f"""#usda 1.0
(
    defaultPrim = "World"
    metersPerUnit = 1
    upAxis = "Z"
)

def Xform "World"
{{
    def Mesh "Cube"
    {{
{_cube_mesh()}
        rel material:binding = </World/Looks/Bricks>
    }}

    def Scope "Looks"
    {{
        def Material "Bricks"
        {{
            token outputs:surface.connect = </World/Looks/Bricks/PreviewSurface.outputs:surface>

            def Shader "PreviewSurface"
            {{
                uniform token info:id = "UsdPreviewSurface"
                color3f inputs:diffuseColor.connect = </World/Looks/Bricks/Albedo.outputs:rgb>
                float inputs:metallic = 0
                float inputs:roughness.connect = </World/Looks/Bricks/Roughness.outputs:r>
                normal3f inputs:normal.connect = </World/Looks/Bricks/Normal.outputs:rgb>
                token outputs:surface
            }}

            def Shader "Albedo"
            {{
                uniform token info:id = "UsdUVTexture"
                asset inputs:file = @textures/albedo.png@
                float2 inputs:st.connect = </World/Looks/Bricks/UVReader.outputs:result>
                token inputs:sourceColorSpace = "sRGB"
                token inputs:wrapS = "repeat"
                token inputs:wrapT = "repeat"
                float3 outputs:rgb
            }}

            def Shader "Normal"
            {{
                uniform token info:id = "UsdUVTexture"
                asset inputs:file = @textures/normal.png@
                float4 inputs:bias = (-1, -1, -1, 0)
                float4 inputs:scale = (2, 2, 2, 1)
                float2 inputs:st.connect = </World/Looks/Bricks/UVReader.outputs:result>
                token inputs:sourceColorSpace = "raw"
                token inputs:wrapS = "repeat"
                token inputs:wrapT = "repeat"
                float3 outputs:rgb
            }}

            def Shader "Roughness"
            {{
                uniform token info:id = "UsdUVTexture"
                asset inputs:file = @textures/roughness.png@
                float2 inputs:st.connect = </World/Looks/Bricks/UVReader.outputs:result>
                token inputs:sourceColorSpace = "raw"
                token inputs:wrapS = "repeat"
                token inputs:wrapT = "repeat"
                float outputs:r
            }}

            def Shader "UVReader"
            {{
                uniform token info:id = "UsdPrimvarReader_float2"
                token inputs:varname = "st"
                float2 outputs:result
            }}
        }}
    }}
}}
"""


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Tworzy testowy pakiet USDG.")
    parser.add_argument("--textures", required=True, type=Path, help="Katalog z mapami PBR.")
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args(argv)

    usda = make_usda()
    staging = args.output.parent / "staging"
    staging.mkdir(parents=True, exist_ok=True)
    (staging / "main.usda").write_text(usda)

    entries: list[tuple[str, Path]] = [("main.usda", staging / "main.usda")]
    for name, source in (
        ("textures/albedo.png", "albedo_00001_.png"),
        ("textures/normal.png", "normal_ogl_00001_.png"),
        ("textures/roughness.png", "roughness_00001_.png"),
    ):
        path = args.textures / source
        if not path.is_file():
            parser.error(f"Brak tekstury: {path}")
        entries.append((name, path))

    data = pack(entries)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(data)
    print(f"Zapisano {args.output} ({len(data)} B)")
    for name, path in entries:
        print(f"  {name} <- {path.name} ({path.stat().st_size} B)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
