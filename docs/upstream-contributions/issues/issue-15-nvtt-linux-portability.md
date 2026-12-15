# omni.flux.nvtt.core assumes a Windows-only NVTT/FreeImage stack

**Status:** draft, not published  
**Component:** `source/extensions/omni.flux.nvtt.core/omni/flux/nvtt/core/library.py`  
**Affected:** toolkit-remix snapshot `3fa9ea2` (`sources/toolkit-remix`)  
**Confidence:** high (source inspection + Linux build/run)

## Summary

The texture core loads `nvtt3*.dll` and `FreeImage.dll` via `ctypes` and calls
Windows-only APIs unconditionally:

- `_NVTT_DIR_TOKEN = "${omni.flux.resources}/deps/tools/nvtt"` points at a
  Windows packman package (`nvtt-exporter-standalone-...-windows-x86_64`);
- `_LIBRARY_GLOB = "nvtt3*.dll"` and `_FREEIMAGE_LIBRARY = "FreeImage.dll"`;
- `_load()` calls `os.add_dll_directory(...)` (absent on Linux);
- `_pin_device()` loads `nvcuda.dll` (Windows CUDA driver name);
- `convert_to_openexr` / `read_linear_image` / `write_openexr` depend on
  FreeImage, and `encode_dds` depends on the NVTT C API.

On Linux, the Toolkit therefore raises `AttributeError`/`NvttUnavailableError`
and cannot encode BC4/BC5/BC7 textures at all, even though the packman dependency
contains only Windows DLLs (`deps/tools/nvtt` is a symlink into the Windows
package).

## Port status / proposed direction

Implemented in this Linux port (`sources/toolkit-remix`):

- `library.py` prefers a native `rtx_texconv` executable (`RTX_TEXCONV`, `PATH`,
  `.data/native/{textures,hdremix,dxvk-core}/rtx_texconv`, ancestor search).
- `encode_dds` delegates BC4/BC5/BC7 to `rtx_texconv` and verifies the written
  DX10/`DXGI_FORMAT` header; BC6H returns an explicit `RuntimeError` because the
  native encoder does not support BC6H.
- `is_openexr` / `is_linear_image` sniff headers without FreeImage/OpenEXR.
- _load() on Linux with `rtx_texconv` present raises an explanatory
  `NvttUnavailableError` for the Windows-only C API instead of trying
  `os.add_dll_directory` / `FreeImage.dll`.
- `rtx_texconv` is built from `bc7enc_rdo` (MIT/public domain) and `stb_image`
  and supports PNG/TGA/BMP/JPG/DDS/KMG -> BC4/BC5/BC7/RGBA8 DDS and KMG,
  mipmaps, sRGB/linear, normal-map renormalization.

Upstream should make the NVTT/FreeImage dependency platform-aware and expose a
Linux-native backend (or the same `rtx_texconv` fallback) rather than shipping
Windows DLLs into the Linux extension cache. Verification: Linux headless test
`tools/tests/texture_tools_test.py` passed (BC4/BC5/BC7/DDS/KMG, DDS header
checks, explicit BC6H/EXR errors); standalone `tools/native/tests/texture_tools_test.py`
passed for CLI formats/filters.
