#!/usr/bin/env bash
# Fetches the official Aftermath SDK headers used by dxvk-remix (packman package
# rtx-remix-aftermath, the same version as the Windows build) into
# .data/packman and links them as .data/deps/aftermath-headers. Only the headers
# are used on Linux: the package's binaries are Windows DLLs, and the Linux
# library is never copied or shipped (see util_aftermath_loader_linux.cpp).
# Without the headers the runtime builds with Aftermath disabled.
set -euo pipefail
_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
source "$_ROOT/tools/env.sh"
VERSION="${AFTERMATH_PACKAGE_VERSION:-2026.3.0.26197}"
export PM_PACKAGES_ROOT="$RTX_REMIX_DATA_DIR/packman"
mkdir -p "$RTX_REMIX_DATA_DIR/deps"
bash "$_ROOT/sources/dxvk-remix/scripts-common/packman/packman" install \
  -l "$RTX_REMIX_DATA_DIR/deps/aftermath-headers" rtx-remix-aftermath "$VERSION"
test -f "$RTX_REMIX_DATA_DIR/deps/aftermath-headers/include/GFSDK_Aftermath_GpuCrashDump.h"
echo "Aftermath headers: $RTX_REMIX_DATA_DIR/deps/aftermath-headers/include"
