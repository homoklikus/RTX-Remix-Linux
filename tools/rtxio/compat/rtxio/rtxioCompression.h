// Linux replacement for the compression entry points of rtxio.dll.
//
// Independent implementation written for the RTX Remix Linux port. It is
// NOT the NVIDIA RTX IO SDK header: it declares only the functions and enum
// values used by the RTX IO sample tools (RtxIoResourcePackager/Extractor),
// with the signatures documented for those samples, and implements them on
// top of the open GDeflate codec (NVIDIA + Microsoft, Apache-2.0) and
// libdeflate's CRC-32 (MIT). GDeflate 1.0 is the bitstream RTX IO writes
// into .pkg blobs (RTXIO_COMPRESSION_GDEFLATE_1_0).
//
// The optional `key` argument (data scrambling key) is not supported: calls
// that pass a non-null key fail instead of guessing a format.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum RTXIOCompressionMethod {
  RTXIO_COMPRESSION_NONE = 0,
  RTXIO_COMPRESSION_GDEFLATE_1_0 = 1,
} RTXIOCompressionMethod;

size_t rtxioGetCompressedUpperBound(RTXIOCompressionMethod method, size_t size);

bool rtxioCompress(uint8_t* output, size_t* outputSize, const uint8_t* input,
                   size_t inputSize, RTXIOCompressionMethod method,
                   uint32_t numWorkers = 1, uint32_t level = 9,
                   const uint8_t* key = nullptr);

bool rtxioDecompress(uint8_t* output, size_t outputSize, const uint8_t* input,
                     size_t inputSize, uint32_t numWorkers = 1,
                     const uint8_t* key = nullptr);

uint32_t rtxioCrc32(uint32_t crc32, const void* input, size_t inputSize);

#ifdef __cplusplus
}
#endif
