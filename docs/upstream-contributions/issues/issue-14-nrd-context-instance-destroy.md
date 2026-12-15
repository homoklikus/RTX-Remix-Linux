# NRDContext destructor does not destroy the NRD instance

**Status:** draft, not published  
**Component:** `src/dxvk/rtx_render/rtx_nrd_context.cpp` (`NRDContext::~NRDContext`)  
**Affected:** baseline port snapshot based on upstream `a64c875`; checked against `sources/dxvk-remix` stage V (`e42f935`)  
**Confidence:** high (static + lifecycle verification on Linux)

## Summary

`NRDContext::release()` calls `nrd::dispatch.DestroyInstance(*m_denoiserInstance)`,
but `NRDContext::~NRDContext()` only destroys GPU resources/pipelines and unloads
the NRD module (`FreeLibrary` on Windows). If a context is destroyed without an
explicit `release()` (for example during teardown or a failed initialization path),
the NRD instance allocated by `CreateInstance` is leaked, and on POSIX the module
was `dlclose`d while the instance still referenced its code/data.

The same destructor unconditionally used `FreeLibrary` and a Windows-only loader,
so the file could not be built or used as a native Linux NRD path.

## Reproduction / evidence

- Baseline source lines: `NRDContext::~NRDContext()` around lines 173-179,
  `NRDContext::release()` around line 1077 in the pre-change file.
- In the Linux port, `libNRD.so` is loaded through `dlopen` and unloaded with
  `dlclose`. Before the fix, a teardown with an initialized NRD instance hit
  shutdown hangs / invalid module lifetime in stress runs; the lifecycle suite
  and `run_hdremix_plugin_tests.sh` now observe clean shutdown after destroying
  the instance before unloading the library.

## Port status

Fixed in the Linux port in `sources/dxvk-remix`:

- `NRDContext::~NRDContext()` now destroys `m_denoiserInstance` (if still non-null)
  before unloading `m_hNRD`.
- Added `nrd::unloadLibrary()` abstraction (`FreeLibrary` on Windows,
  `dlclose` on POSIX).
- Added native Linux `dlopen` search order (`RTX_REMIX_NRD_LIBRARY`, module dir,
  executable dir, cwd, loader search path) and validation of required entry points.

The Linux sources were compiled into `libdxvk_native.a` (232 modules, 0 errors)
and verified by lifecycle/plugin/offscreen runs; Windows execution was not
available in this environment.

## Proposed upstream fix (Windows-compatible)

Destroy the instance before unloading the module in `~NRDContext()` (or call
`release()` in the destructor) and keep the Windows loader path unchanged.
The destruction is idempotent because `release()` nulls `m_denoiserInstance`.
