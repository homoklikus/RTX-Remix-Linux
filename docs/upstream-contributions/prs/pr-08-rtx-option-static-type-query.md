# PR draft: Make `RtxOption::getOptionType()` static

**Status:** draft, not published  
**Issue:** `issues/issue-12-rtx-option-member-call-before-base-construction.md`  
**Patch:** `0012`  
**Confidence:** high

## Summary

`RtxOption<T>` constructors call non-static `getOptionType()` in the
`RtxOptionImpl` base-class mem-initializer, which is a member call on the
not-yet-constructed derived object (UB; caught by UBSan vptr check). The
function depends only on template type `T`, so making it `static` removes the
UB with no behavior or layout change.

## Change

- `src/dxvk/rtx_render/rtx_option.h`: `OptionType getOptionType() const` ->
  `static OptionType getOptionType()`.

## Testing

Build with `-fsanitize=address,undefined` / `-fno-sanitize-recover=all` and run
`native` lifecycle tests; UBSan no longer aborts in static initialization.
MSVC/Windows not executed in this environment; C++17 standard compatible.
