// Linux port: the RTX IO GPU API (rtxio.h) is not available. The sample
// tools use only the source flags (stored in package blob descriptors) and
// the minimal data alignment of RTX IO blobs; they are defined here with the
// same values.
#pragma once
#include "rtxioCompression.h"

static const size_t kRtxIoDataAlignment = 4;

typedef enum RTXIOSourceFlags {
  RTXIO_SRC_FLAG_D3D12_ALIGNMENT = 1,
  RTXIO_SRC_FLAG_GPU_MEMORY = 2,
} RTXIOSourceFlags;
