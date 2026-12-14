// Minimal reproduction for the conditional extension table in
// DxvkAdapter::createDevice (dxvk_adapter.cpp:354-400).
// The fixed-size std::array has 43 slots; the three KHR ray-tracing extensions
// are only listed under #ifdef _WIN64. When _WIN64 is not defined the array
// contains 40 pointers plus 3 null entries, and DxvkNameSet::enableExtensions
// (dxvk_extensions.cpp:38-42) dereferences every entry unconditionally.
//
// Compile without -DWIN64 to detect the null entries; -DWIN64 models the official
// Windows 64-bit build where all 43 slots are populated.
#include <array>
#include <cstdio>

int main() {
  int a = 1, b = 2, c = 3;
  // 40 entries below, 3 conditional entries in the middle; 43-sized std::array.
  std::array<int*, 43> entries = {{
    &a, &b, &c, &a, &b, &c, &a, &b, &c, &a,
    &a, &b, &c, &a, &b, &c, &a, &b, &c, &a,
    &a, &b, &c, &a, &b, &c, &a, &b, &c, &a,
    &a, &b, &c, &a, &b, &c, &a, &b, &c, &a,
#ifdef WIN64
    &a, &b, &c,
#endif
  }};
  int nullCount = 0;
  for (int* p : entries) {
    if (!p) ++nullCount;
  }
  std::printf("entries=%zu null_entries=%d (DxvkNameSet::enableExtensions would dereference ext->mode())\n",
              entries.size(), nullCount);
  return nullCount == 0 ? 0 : 1;
}
