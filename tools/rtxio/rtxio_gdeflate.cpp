// Linux implementation of the rtxio compression helpers declared in
// compat/rtxio/rtxioCompression.h. The stream codec (RTX IO GDeflate 1.0
// chunk layout) is shared with the runtime:
// sources/dxvk-remix/src/dxvk/rtx_render/rtx_io_gdeflate_linux.{h,cpp}.
#include "rtxio/rtxioCompression.h"

#include <rtx_io_gdeflate_linux.h>
#include <libdeflate.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace rg = dxvk::rtxio_gdeflate;

extern "C" {

size_t rtxioGetCompressedUpperBound(RTXIOCompressionMethod method, size_t size) {
  return method == RTXIO_COMPRESSION_GDEFLATE_1_0 ? rg::compressedUpperBound(size) : size;
}

bool rtxioCompress(uint8_t* output, size_t* outputSize, const uint8_t* input,
                   size_t inputSize, RTXIOCompressionMethod method,
                   uint32_t numWorkers, uint32_t level, const uint8_t* key) {
  if (key != nullptr || output == nullptr || outputSize == nullptr) {
    return false;
  }
  if (method == RTXIO_COMPRESSION_NONE) {
    if (*outputSize < inputSize) {
      return false;
    }
    std::memcpy(output, input, inputSize);
    *outputSize = inputSize;
    return true;
  }
  if (method != RTXIO_COMPRESSION_GDEFLATE_1_0) {
    return false;
  }
  std::vector<uint8_t> blob;
  if (!rg::compress(input, inputSize, level, numWorkers, blob) || blob.size() > *outputSize) {
    return false;
  }
  std::memcpy(output, blob.data(), blob.size());
  *outputSize = blob.size();
  return true;
}

bool rtxioDecompress(uint8_t* output, size_t outputSize, const uint8_t* input,
                     size_t inputSize, uint32_t numWorkers, const uint8_t* key) {
  if (key != nullptr) {
    return false;
  }
  return rg::decompress(input, inputSize, output, outputSize, numWorkers);
}

uint32_t rtxioCrc32(uint32_t crc32, const void* input, size_t inputSize) {
  return libdeflate_crc32(crc32, input, inputSize);
}

}  // extern "C"
