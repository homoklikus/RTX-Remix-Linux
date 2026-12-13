"""Scena PBR z mapami wygenerowanymi przez ComfyUI/PBRify.

Tworzy scenę z materiałem UsdPreviewSurface korzystającym z albedo, normalnej,
roughness i wysokości wygenerowanych przez workflow `integration_pbrify`,
renderuje ją w aktywnym backendzie (RTX) i zapisuje zrzut oraz plik USDA.

Uruchamiane przez `--exec` (headless).
"""

import asyncio
import os
import shutil

import carb.settings
import omni.kit.app
import omni.kit.viewport.utility as vp_util
import omni.usd
from pxr import Gf, Sdf, UsdGeom, UsdLux, UsdShade

GEN_DIR = os.path.join(
    os.environ["RTX_REMIX_DATA_DIR"], "generated", os.environ.get("PBRIFY_SET", "pbrify")
)
SRC_DIR = os.environ.get(
    "PBRIFY_SRC_DIR",
    os.path.join(
        os.environ["RTX_REMIX_DATA_DIR"], "comfyui", "ComfyUI", "output", "2026_12_13_17_41_12"
    ),
)
OUT_DIR = os.environ.get("PBRIFY_OUT_DIR", os.path.join(os.environ["RTX_REMIX_ROOT"], "docs"))
SCENE_PATH = os.path.join(GEN_DIR, "pbrify_scene.usda")


def _copy_maps() -> dict:
    """Kopiuje wygenerowane mapy do katalogu sceny i zwraca ich ścieżki."""
    os.makedirs(GEN_DIR, exist_ok=True)
    mapping = {
        "albedo": "albedo_00001_.png",
        "normal": "normal_ogl_00001_.png",
        "roughness": "roughness_00001_.png",
        "height": "height_00001_.png",
    }
    result = {}
    for key, name in mapping.items():
        src = os.path.join(SRC_DIR, name)
        dst = os.path.join(GEN_DIR, name)
        if not os.path.exists(dst):
            shutil.copy2(src, dst)
        result[key] = dst
    return result


def _texture(stage, path: str, file_path: str, color_space: str, scale=None, bias=None):
    """Tworzy węzeł UsdUVTexture."""
    tex = UsdShade.Shader.Define(stage, path)
    tex.CreateIdAttr("UsdUVTexture")
    tex.CreateInput("file", Sdf.ValueTypeNames.Asset).Set(file_path)
    tex.CreateInput("sourceColorSpace", Sdf.ValueTypeNames.Token).Set(color_space)
    tex.CreateInput("wrapS", Sdf.ValueTypeNames.Token).Set("repeat")
    tex.CreateInput("wrapT", Sdf.ValueTypeNames.Token).Set("repeat")
    tex.CreateInput("st", Sdf.ValueTypeNames.Float2).Set(Gf.Vec2f(0, 0))
    if scale is not None:
        tex.CreateInput("scale", Sdf.ValueTypeNames.Float4).Set(Gf.Vec4f(*scale))
    if bias is not None:
        tex.CreateInput("bias", Sdf.ValueTypeNames.Float4).Set(Gf.Vec4f(*bias))
    return tex


def _material(stage, path: str, maps: dict, tiling: float = 1.0):
    """Materiał PBR z czterema mapami PBRify."""
    material = UsdShade.Material.Define(stage, path)
    shader = UsdShade.Shader.Define(stage, f"{path}/PreviewSurface")
    shader.CreateIdAttr("UsdPreviewSurface")
    shader.CreateInput("metallic", Sdf.ValueTypeNames.Float).Set(0.0)
    shader.CreateInput("roughness", Sdf.ValueTypeNames.Float).Set(0.5)

    st_reader = UsdShade.Shader.Define(stage, f"{path}/PrimvarReader_st")
    st_reader.CreateIdAttr("UsdPrimvarReader_float2")
    st_reader.CreateInput("varname", Sdf.ValueTypeNames.Token).Set("st")
    st_out = st_reader.CreateOutput("result", Sdf.ValueTypeNames.Float2)

    transform = UsdShade.Shader.Define(stage, f"{path}/Transform2d")
    transform.CreateIdAttr("UsdTransform2d")
    transform.CreateInput("in", Sdf.ValueTypeNames.Float2).ConnectToSource(st_out)
    transform.CreateInput("scale", Sdf.ValueTypeNames.Float2).Set(Gf.Vec2f(tiling, tiling))
    transform_out = transform.CreateOutput("result", Sdf.ValueTypeNames.Float2)

    albedo = _texture(stage, f"{path}/Albedo", maps["albedo"], "sRGB")
    albedo.CreateInput("st", Sdf.ValueTypeNames.Float2).ConnectToSource(transform_out)
    albedo_out = albedo.CreateOutput("rgb", Sdf.ValueTypeNames.Float3)
    shader.CreateInput("diffuseColor", Sdf.ValueTypeNames.Float3).ConnectToSource(albedo_out)

    normal = _texture(
        stage,
        f"{path}/Normal",
        maps["normal"],
        "raw",
        scale=(2.0, 2.0, 2.0, 1.0),
        bias=(-1.0, -1.0, -1.0, 0.0),
    )
    normal.CreateInput("st", Sdf.ValueTypeNames.Float2).ConnectToSource(transform_out)
    normal_out = normal.CreateOutput("rgb", Sdf.ValueTypeNames.Float3)
    if os.environ.get("PBRIFY_VARIANT", "full") != "flat_normal":
        shader.CreateInput("normal", Sdf.ValueTypeNames.Float3).ConnectToSource(normal_out)

    rough = _texture(stage, f"{path}/Roughness", maps["roughness"], "raw")
    rough.CreateInput("st", Sdf.ValueTypeNames.Float2).ConnectToSource(transform_out)
    rough_out = rough.CreateOutput("r", Sdf.ValueTypeNames.Float)
    if os.environ.get("PBRIFY_VARIANT", "full") != "constant_rough":
        shader.CreateInput("roughness", Sdf.ValueTypeNames.Float).ConnectToSource(rough_out)
    else:
        shader.CreateInput("roughness", Sdf.ValueTypeNames.Float).Set(0.2)

    height = _texture(stage, f"{path}/Height", maps["height"], "raw")
    height.CreateInput("st", Sdf.ValueTypeNames.Float2).ConnectToSource(transform_out)
    height_out = height.CreateOutput("r", Sdf.ValueTypeNames.Float)
    shader.CreateInput("displacement", Sdf.ValueTypeNames.Float).ConnectToSource(height_out)

    material.CreateSurfaceOutput().ConnectToSource(shader.ConnectableAPI(), "surface")
    return material


def _bind(prim, material) -> None:
    UsdShade.MaterialBindingAPI(prim).Bind(material)


def _mesh(stage, path, points, counts, indices, uvs, normals):
    """Tworzy siatkę z primvarami UV i normalnymi (faceVarying)."""
    mesh = UsdGeom.Mesh.Define(stage, path)
    mesh.CreatePointsAttr(points)
    mesh.CreateFaceVertexCountsAttr(counts)
    mesh.CreateFaceVertexIndicesAttr(indices)
    mesh.CreateSubdivisionSchemeAttr("none")
    pv = UsdGeom.PrimvarsAPI(mesh.GetPrim())
    st = pv.CreatePrimvar("st", Sdf.ValueTypeNames.TexCoord2fArray, UsdGeom.Tokens.faceVarying)
    st.Set(uvs)
    nrm = pv.CreatePrimvar("normals", Sdf.ValueTypeNames.Normal3fArray, UsdGeom.Tokens.faceVarying)
    nrm.Set(normals)
    return mesh


def _plane_mesh(stage, path, size):
    h = size * 0.5
    points = [(-h, -h, 0), (h, -h, 0), (h, h, 0), (-h, h, 0)]
    uvs = [(0, 0), (1, 0), (1, 1), (0, 1)]
    normals = [(0, 0, 1)] * 4
    return _mesh(stage, path, points, [4], [0, 1, 2, 3], uvs, normals)


def _box_mesh(stage, path, size):
    h = size * 0.5
    # Każda ściana: 4 wierzchołki, własne UV i normalna.
    faces = [
        ((-h, -h, h), (h, -h, h), (h, h, h), (-h, h, h), (0, 0, 1)),
        ((h, -h, -h), (-h, -h, -h), (-h, h, -h), (h, h, -h), (0, 0, -1)),
        ((h, -h, h), (h, -h, -h), (h, h, -h), (h, h, h), (1, 0, 0)),
        ((-h, -h, -h), (-h, -h, h), (-h, h, h), (-h, h, -h), (-1, 0, 0)),
        ((-h, h, h), (h, h, h), (h, h, -h), (-h, h, -h), (0, 1, 0)),
        ((-h, -h, -h), (h, -h, -h), (h, -h, h), (-h, -h, h), (0, -1, 0)),
    ]
    points, uvs, normals, indices = [], [], [], []
    quad_uv = [(0, 0), (1, 0), (1, 1), (0, 1)]
    for corners in faces:
        base = len(points)
        for corner in corners[:4]:
            points.append(corner)
        uvs.extend(quad_uv)
        normals.extend([corners[4]] * 4)
        indices.extend([base, base + 1, base + 2, base + 3])
    return _mesh(stage, path, points, [4] * 6, indices, uvs, normals)


def _sphere_mesh(stage, path, radius, segments=96, rings=48):
    import math

    points, uvs, normals, counts, indices = [], [], [], [], []
    for r in range(rings + 1):
        v = r / rings
        theta = v * math.pi
        for s in range(segments + 1):
            u = s / segments
            phi = u * 2.0 * math.pi
            nx = math.sin(theta) * math.cos(phi)
            ny = math.sin(theta) * math.sin(phi)
            nz = math.cos(theta)
            points.append((nx * radius, ny * radius, nz * radius))
            normals.append((nx, ny, nz))
            uvs.append((u, 1.0 - v))
    stride = segments + 1
    for r in range(rings):
        for s in range(segments):
            a = r * stride + s
            b = a + 1
            c = a + stride + 1
            d = a + stride
            counts.append(4)
            indices.extend([a, b, c, d])
    return _mesh(stage, path, points, counts, indices, uvs, normals)


def _build_scene(stage, maps: dict) -> None:
    UsdGeom.SetStageUpAxis(stage, UsdGeom.Tokens.z)
    UsdGeom.SetStageMetersPerUnit(stage, 1.0)

    ground = _plane_mesh(stage, "/World/Ground", 600.0)
    _bind(
        ground.GetPrim(),
        _material(
            stage, "/World/Looks/PBRifyGround", maps, tiling=float(os.environ.get("PBRIFY_TILING", "6"))
        ),
    )

    sphere = _sphere_mesh(stage, "/World/Sphere", 90.0)
    UsdGeom.Xformable(sphere).AddTranslateOp().Set(Gf.Vec3d(-150, 0, 90))
    _bind(sphere.GetPrim(), _material(stage, "/World/Looks/PBRifySphere", maps, tiling=1.0))

    cube = _box_mesh(stage, "/World/Cube", 150.0)
    UsdGeom.Xformable(cube).AddTranslateOp().Set(Gf.Vec3d(170, 0, 75))
    _bind(cube.GetPrim(), _material(stage, "/World/Looks/PBRifyCube", maps, tiling=1.0))

    dome = UsdLux.DomeLight.Define(stage, "/World/DomeLight")
    dome.GetIntensityAttr().Set(900.0)
    dome.GetColorAttr().Set(Gf.Vec3f(0.85, 0.9, 1.0))

    key = UsdLux.SphereLight.Define(stage, "/World/KeyLight")
    key.GetIntensityAttr().Set(180000.0)
    key.GetRadiusAttr().Set(60.0)
    UsdGeom.Xformable(key).AddTranslateOp().Set(Gf.Vec3d(300, -350, 600))

    camera = UsdGeom.Camera.Define(stage, "/World/Camera")
    UsdGeom.Xformable(camera).AddTranslateOp().Set(Gf.Vec3d(0, -760, 330))
    UsdGeom.Xformable(camera).AddRotateXYZOp().Set(Gf.Vec3f(72, 0, 0))
    camera.GetFocalLengthAttr().Set(32.0)
    camera.GetClippingRangeAttr().Set(Gf.Vec2f(10.0, 5000.0))


async def main() -> None:
    app = omni.kit.app.get_app()
    maps = _copy_maps()
    print("PROBE maps:", {k: os.path.basename(v) for k, v in maps.items()})

    context = omni.usd.get_context()
    await context.new_stage_async()
    _build_scene(context.get_stage(), maps)
    stage = context.get_stage()
    stage.SetDefaultPrim(stage.GetPrimAtPath("/World"))
    os.makedirs(GEN_DIR, exist_ok=True)
    stage.GetRootLayer().Export(SCENE_PATH)
    print("PROBE scene saved:", SCENE_PATH)

    for _ in range(20):
        await app.next_update_async()

    viewport = vp_util.get_active_viewport()
    if viewport is None:
        window = vp_util.create_viewport_window("PBRify Test", width=1280, height=720)
        for _ in range(20):
            await app.next_update_async()
        viewport = window.viewport_api if window else None
    if viewport is None:
        print("PROBE viewport missing")
        app.post_quit(1)
        return

    viewport.camera_path = "/World/Camera"
    for _ in range(int(os.environ.get("PBRIFY_FRAMES", "400"))):
        await app.next_update_async()

    os.makedirs(OUT_DIR, exist_ok=True)
    name = os.environ.get("PBRIFY_SHOT", "zrzut-pbrify-rtx.png")
    out_path = os.path.join(OUT_DIR, name)
    capture = vp_util.capture_viewport_to_file(viewport, out_path)
    await capture.wait_for_result()
    await asyncio.sleep(0.5)

    settings = carb.settings.get_settings()
    print("PROBE renderer:", settings.get("/app/renderer/active"))
    print("PROBE engine:", viewport.hydra_engine, viewport.render_mode)
    print("PROBE captured:", out_path, os.path.getsize(out_path) if os.path.exists(out_path) else 0)
    app.post_quit(0)


asyncio.ensure_future(main())
