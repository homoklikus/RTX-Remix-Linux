/*
* Copyright (c) 2021-2025, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/
#define _CRT_SECURE_NO_WARNINGS
#define _FILE_OFFSET_BITS 64

#include <rtxio/rtxio.h>
#include <rtxio/rtxioCompression.h>
#include <string.h>
#include <assert.h>
#include <string>
#include <fstream>
#include <vector>
#include <filesystem>

#include "common/ResourcePack.h"

#define TINYDDSLOADER_IMPLEMENTATION
#include "tinyddsloader/tinyddsloader.h"

#include "popl/popl.hpp"
#include "common/DxgiToVulkan.h"

#ifndef WIN32
#define _ftelli64 ftello
#endif

// Texture levels smaller than this size will be put together into a single data blob.
static constexpr uint32_t kMinLooseTextureLevelSize = 65536;

// D3D12 alignments
static constexpr uint32_t kD3D12PitchAlignment = 256;
static constexpr uint32_t kD3D12DataAlignment = 512;

template<typename T>
static inline T Align(T v, T a)
{
    return (v + a - 1) & ~(a - 1);
}

inline std::string trim(const char* cstr)
{
    // Skip forward
    size_t i = 0;
    while (cstr[i] && !isalnum(cstr[i]))
    {
        ++i;
    }

    std::string str(cstr + i);

    // Remove trailing spaces if any
    i = str.length();
    while (i && !isalnum(str[i - 1]))
    {
        str[i - 1] = 0;
        --i;
    }

    str.resize(i);

    return str;
}

static std::vector<uint8_t> compressBuffer(const void* data, size_t dataSize, uint32_t level, uint32_t& crc32)
{
    const auto method = RTXIO_COMPRESSION_GDEFLATE_1_0;

    std::vector<uint8_t> compressed(rtxioGetCompressedUpperBound(method, dataSize));
    size_t compressedSize = compressed.size();

    if (level == 0)
    {
        compressed.resize(dataSize);
        memcpy(compressed.data(), data, dataSize);
    }
    else
    {
        if (rtxioCompress(compressed.data(), &compressedSize,
            reinterpret_cast<const uint8_t*>(data), dataSize, method, 16, level))
        {
            compressed.resize(compressedSize);
        }
    }

    crc32 = rtxioCrc32(0, data, dataSize);

    return compressed;
}

static std::vector<uint8_t> compressFile(const char* inFile, size_t& uncompressedSize, uint32_t level, uint32_t& crc32)
{
    std::vector<uint8_t> uncompressed;

    if (FILE* f = fopen(inFile, "rb"))
    {
        fseek(f, 0, SEEK_END);
        uncompressed.resize(ftell(f));
        fseek(f, 0, SEEK_SET);

        fread(uncompressed.data(), 1, uncompressed.size(), f);
        fclose(f);

        uncompressedSize = uncompressed.size();
        return compressBuffer(uncompressed.data(), uncompressed.size(), level, crc32);
    }
    else
    {
        printf("Unable to load file %s. Skipping.\n", inFile);
    }

    return {};
}

static uint64_t GetNextAlignedFileOffset(FILE* f,
    RTXIOCompressionMethod compression, bool isD3D12Texture)
{
    if (isD3D12Texture && compression == RTXIO_COMPRESSION_NONE)
    {
        // In D3D12 even the uncompressed texture data must be packaged
        // with D3D12 alignment restrictions

        uint64_t curOffset = _ftelli64(f);
        uint64_t newOffset = Align<uint64_t>(curOffset, kD3D12DataAlignment);
        uint64_t padSize = newOffset - curOffset;

        // write zero padding
        static uint8_t buf[kD3D12DataAlignment] = { 0 };
        fwrite(buf, padSize, 1, f);

        return newOffset;
    }

    // RTX IO compressed data must have minimum 4-byte data alignment on disk.
    // The compressed blobs produced by RTX IO compressor are guaranteed to be 4-byte aligned
    // so if stacked one after another like in this example there's no need for
    // any additional alignment or padding.
    //
    // Adding an assertion to make sure the above statement is true.
    assert((_ftelli64(f) & (kRtxIoDataAlignment - 1)) == 0 && "RTX IO data must be at least 4-byte aligned!");

    return _ftelli64(f);
}

static std::vector<uint8_t> generateTextureRGBA(uint32_t width, uint32_t height, int noise)
{
    std::vector<uint8_t> out(width*height*sizeof(uint32_t));

    #define MAKE_RGBA(r, g, b) (0xff000000 | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r))

    const float noiseScale = 0.1f * noise / RAND_MAX;
    for (uint32_t y = 0; y < height; y++)
    {
        auto *pl = reinterpret_cast<uint32_t*>(out.data()) + (y * width);
        for (uint32_t x = 0; x < width; x++)
        {
            uint8_t b = 0xff - uint8_t(rand() * noiseScale);
            *pl++ = MAKE_RGBA(x * 255.0 / width, y * 255.0 / height, b);
        }
    }

    return out;
}

// A trivial resource packager implementation
int main(int argc, char* argv[])
{
    popl::OptionParser op("Usage");
    auto opHelp = op.add<popl::Switch>("h", "help", "Show this help.");
    auto opResourceFile = op.add<popl::Value<std::string>, popl::Attribute::optional>("l", "", "arg - resource list filename.\n"
        "Create a package with resources from a plain text resource list file containing\n"
        "fully qualified paths to the resource files. Accepted file formats: dds.\n"
        "Other file formats will be packaged as raw buffers.\n");
    auto opOutFile = op.add<popl::Value<std::string>>("o", "", "arg - resource package filename.");
    auto opBaseDir = op.add<popl::Value<std::string>, popl::Attribute::optional>("b", "base", "Base folder. Will be removed from resource filenames.");
    auto opGenerate = op.add<popl::Value<uint32_t>, popl::Attribute::optional>("g", "generate", "arg - number of textures.\n"
        "Create a package with generated 2D textures with random content.");
    auto opCompression = op.add<popl::Value<uint32_t>, popl::Attribute::optional>("c", "compression", "compression level [0..12]");
    auto opD3D12Align = op.add<popl::Switch, popl::Attribute::optional>("d", "d3d12", "Use D3D12 texture pitch and placement alignments.");
    auto opVkFormat = op.add<popl::Switch, popl::Attribute::optional>("v", "vulkan", "Use Vulkan image format value instead of directly copying format from DDS.");
    auto opTailMips = op.add<popl::Value<uint32_t>, popl::Attribute::optional>("m", "tailMips", "Number of mip levels to package into tail blob.");
    auto opScramble = op.add<popl::Switch, popl::Attribute::optional>("s", "scramble", "Scramble resources.");
    auto opTopMip = op.add<popl::Value<uint32_t>, popl::Attribute::optional>("t", "topMip", "Largest mip level to package.");
    auto opSplitSize = op.add<popl::Value<size_t>, popl::Attribute::optional>("", "split", "Create multiple packages with the approximate size in MB.");
    auto opSortMode = op.add<popl::Value<std::string>, popl::Attribute::optional>("", "sort", "Sort resources by: 'time' (modification timestamp) or 'name' (alphabetically).");

    try
    {
        op.parse(argc, argv);
    }
    catch(...)
    {
        std::cout << "Unable to parse command line\n";
        return -1;
    };

    if (opHelp->count() == 1 || !opOutFile->is_set() || (!opResourceFile->is_set() && !opGenerate->is_set()))
    {
        std::cout << op << "\n";
        return 0;
    }

    const uint32_t level = opCompression->value_or(9);
    const RTXIOCompressionMethod compression = level > 0 ?
        RTXIO_COMPRESSION_GDEFLATE_1_0 : RTXIO_COMPRESSION_NONE;

    const uint32_t pitchAlignment = opD3D12Align->is_set() ? kD3D12PitchAlignment : kRtxIoDataAlignment;
    const uint32_t layerAlignment = opD3D12Align->is_set() ? kD3D12DataAlignment : kRtxIoDataAlignment;
    const uint32_t topMip = opTopMip->is_set() ? opTopMip->value() : 0;

    printf("Using compression level %d\n", level);
    if (opVkFormat->is_set()) printf("Using Vulkan format values.\n");
    if (opD3D12Align->is_set()) printf("Using D3D12 texture pitch and placement alignments.\n");
    if (opTailMips->is_set()) printf("Num tail mip levels: %d\n", opTailMips->value());
    if (opTopMip->is_set()) printf("Largest mip level: %d\n", opTopMip->value());
    if (opBaseDir->is_set()) printf("Base folder: %s\n", opBaseDir->value().c_str());

    struct FileInfo
    {
        std::string name;
        std::string path;
        uint64_t ts;

        FileInfo(std::string name_, std::string path_, uint64_t ts_)
            : name(std::move(name_))
            , path(std::move(path_))
            , ts(ts_)
        {}
    };

    std::vector<FileInfo> resources;

    if (opGenerate->is_set())
    {
        const uint32_t numResources = opGenerate->value();

        std::string name("_generated texture 2d_");
        for (uint32_t n = 0; n < numResources; n++)
            resources.emplace_back(name, name, 0);

        printf("Generating %zd textures.\n", resources.size());
    }
    else
    {
        if (FILE* f = fopen(opResourceFile->value().c_str(), "r"))
        {
            while (true)
            {
                char str[2048] = { 0 };
                fgets(str, sizeof(str), f);

                auto filename = trim(str);

                if (filename.empty())
                    break;

                // check for yaml-style, <name_in_package>: <path_on_disk>
                size_t sep = filename.find(':');
                if (sep >= 2 && sep != std::string::npos)
                {
                    filename[sep] = 0;
                    auto name = trim(filename.c_str());
                    auto path = trim(filename.c_str() + sep + 1);

                    std::error_code err;
                    uint64_t ts = std::filesystem::last_write_time(path, err).time_since_epoch().count();

                    if (err)
                    {
                        printf("Warning: unable to get timestamp for file %s. Err: %s\n",
                            path.c_str(), err.message().c_str());
                    }

                    resources.emplace_back(name, path, ts);
                }
                else
                {
                    std::error_code err;
                    uint64_t ts = std::filesystem::last_write_time(filename, err).time_since_epoch().count();

                    if (err)
                    {
                        printf("Warning: unable to get timestamp for file %s. Err: %s\n",
                            filename.c_str(), err.message().c_str());
                    }

                    if (opBaseDir->is_set())
                    {
                        // Make resource name relative to the base path
                        auto relativePath = std::filesystem::relative(filename, opBaseDir->value());
                        resources.emplace_back(relativePath.string(), filename, ts);
                    }
                    else
                    {
                        resources.emplace_back(filename, filename, ts);
                    }
                }

                if (feof(f))
                    break;
            }

            fclose(f);
        }

        printf("Packaging %zd resources.\n", resources.size());
    }

    if (resources.empty())
        return 0;

    // Sort resources if enabled
    if (opSortMode->is_set())
    {
        const std::string sortMode = opSortMode->value();
        if (sortMode == "time")
        {
            std::sort(resources.begin(), resources.end(), 
                [](const FileInfo& a, const FileInfo& b) { return a.ts < b.ts; });
            printf("Resources sorted by last write timestamp.\n");
        }
        else if (sortMode == "name")
        {
            std::sort(resources.begin(), resources.end(),
                [](const FileInfo& a, const FileInfo& b) { return a.name < b.name; });
            printf("Resources sorted alphabetically by name.\n");
        }
        else
        {
            printf("Unknown sort mode '%s'. Valid options are 'time' or 'name'.\n", sortMode.c_str());
            return -1;
        }
    }

    uint32_t packageIndex = 0;
    uint32_t resIdx = 0;

    while (resIdx < resources.size())
    {
        std::string outFileName = opOutFile->value();

        if (opSplitSize->is_set())
        {
            // Create output filename with index
            char indexStr[8];
            snprintf(indexStr, sizeof(indexStr), "%03d", packageIndex);

            if (outFileName.find('.') != std::string::npos)
            {
                // Insert index before file extension
                size_t dot = outFileName.find_last_of('.');
                outFileName.insert(dot, indexStr);
            }
            else
            {
                // No extension, append index
                outFileName += indexStr;
            }
        }

        FILE* f = fopen(outFileName.c_str(), "wb");

        if (nullptr == f)
        {
            printf("Unable to create output file %s\n", outFileName.c_str());
            return -1;
        }

        fseek(f, sizeof(ResourcePack::Header), SEEK_SET);

        std::vector<ResourcePack::BlobDesc> blobDescs;
        std::vector<ResourcePack::ResourceDesc> resourceDescs(resources.size());

        std::vector<uint8_t> resourceNames;
        resourceNames.reserve(32 * resources.size());

        uint32_t blobIdx = 0;
        uint32_t startIdx = resIdx;
        for (uint32_t n = startIdx; n < resources.size(); n++, resIdx++)
        {
            auto& resource = resources[resIdx];
            auto& resourceDesc = resourceDescs[n - startIdx];
            auto& resourceName = resource.name;
            auto& resourceFile = resource.path;

            printf("[%0.1f%%] Packaging file %s to %s\n", (100.f * resIdx) / resources.size(),
                resourceFile.c_str(), resourceName.c_str());

            if (resourceName == "_generated texture 2d_")
            {
                // generate a 2d texture
                resourceDesc.type = ResourcePack::ResourceDesc::Type::TEXTURE_2D;
                resourceDesc.width = 256 << (rand()%5);
                resourceDesc.height = 256 << (rand()%5);
                resourceDesc.depth = 1;
                resourceDesc.format = static_cast<uint8_t>(
                    tinyddsloader::DDSFile::DXGIFormat::R8G8B8A8_UNorm);

                resourceDesc.numMips = 1;
                resourceDesc.arraySize = 1;
                resourceDesc.baseBlobIdx = blobIdx;
                resourceDesc.numTailMips = 0;

                printf("Generating %dx%d texture\n", resourceDesc.width, resourceDesc.height);

                auto texture = generateTextureRGBA(resourceDesc.width,
                    resourceDesc.height, 81 + (rand()&31));

                uint32_t crc32;
                auto blobData = compressBuffer(texture.data(), texture.size(), level, crc32);

                ResourcePack::BlobDesc blobDesc;
                blobDesc.offset = GetNextAlignedFileOffset(f, compression, opD3D12Align->is_set());
                blobDesc.compression = compression;
                blobDesc.flags = opD3D12Align->is_set() ? RTXIO_SRC_FLAG_D3D12_ALIGNMENT : 0;
                blobDesc.size = static_cast<uint32_t>(blobData.size());
                blobDesc.crc32 = crc32;

                blobDescs.emplace_back(blobDesc);

                fwrite(blobData.data(), 1, blobData.size(), f);
                ++blobIdx;
            }
            else if (resourceFile.find(".dds") != std::string::npos || resourceFile.find(".DDS") != std::string::npos)
            {
                // package a dds texture
                tinyddsloader::DDSFile dds;
                auto ret = dds.Load(resourceFile.c_str());

                if (ret != tinyddsloader::Result::Success)
                {
                    printf("Unable to load file %s. Error code %d. Skipping.\n", resourceFile.c_str(), ret);
                    --n;
                    continue;
                }

                resourceDesc.type = ResourcePack::ResourceDesc::Type::UNKNOWN;
                switch (dds.GetTextureDimension())
                {
                case tinyddsloader::DDSFile::TextureDimension::Texture1D:
                    resourceDesc.type = ResourcePack::ResourceDesc::Type::TEXTURE_1D;
                    break;
                case tinyddsloader::DDSFile::TextureDimension::Texture2D:
                    resourceDesc.type = ResourcePack::ResourceDesc::Type::TEXTURE_2D;
                    break;
                case tinyddsloader::DDSFile::TextureDimension::Texture3D:
                    resourceDesc.type = ResourcePack::ResourceDesc::Type::TEXTURE_3D;
                    break;
                };

                if (resourceDesc.type == ResourcePack::ResourceDesc::Type::UNKNOWN)
                {
                    printf("Unknown texture type. Skipping %s.\n", resourceFile.c_str());
                    --n;
                    continue;
                }

                resourceDesc.format = static_cast<uint8_t>(dds.GetFormat());

                if (opVkFormat->is_set())
                {
                    // Use Vulkan format
                    VkFormat format = s_dxgiFormat2VkFormatDesc[resourceDesc.format].format;
                    resourceDesc.format = static_cast<uint8_t>(format);
                    if (format > 255)
                    {
                        printf("Unsupported Vulkan format %x in %s\n", format, resourceFile.c_str());
                        --n;
                        continue;
                    }
                }

                resourceDesc.width = dds.GetWidth();
                resourceDesc.height = dds.GetHeight();
                resourceDesc.depth = dds.GetDepth();

                resourceDesc.numMips = std::max<int>(1, (int)dds.GetMipCount() - (int)topMip);
                resourceDesc.arraySize = dds.GetArraySize();
                resourceDesc.baseBlobIdx = blobIdx;

                if (uint16_t numTailMips = opTailMips->value_or(0))
                {
                    resourceDesc.numTailMips = std::min<uint16_t>(numTailMips, resourceDesc.numMips);
                }
                else
                {
                    for (uint32_t mipIdx = 0; mipIdx < resourceDesc.numMips; mipIdx++)
                    {
                        const uint32_t mipLevel = std::min<uint32_t>(mipIdx + topMip, resourceDesc.numMips);
                        const auto* imageData = dds.GetImageData(mipLevel, 0);
                        if (imageData && imageData->m_memSlicePitch*imageData->m_depth < kMinLooseTextureLevelSize)
                        {
                            resourceDesc.numTailMips = resourceDesc.numMips - mipIdx;
                            break;
                        }
                    }
                }

                const uint32_t numLooseMips = resourceDesc.numMips - resourceDesc.numTailMips;

                for (uint32_t arrayIdx = 0; arrayIdx < resourceDesc.arraySize; arrayIdx++)
                {
                    for (uint32_t mipIdx = 0; mipIdx < numLooseMips; mipIdx++)
                    {
                        const uint32_t mipLevel = std::min<uint32_t>(mipIdx + topMip, resourceDesc.numMips);
                        const auto* imageData = dds.GetImageData(mipLevel, arrayIdx);

                        uint32_t crc32;
                        auto blobData = compressBuffer(imageData->m_mem, imageData->m_memSlicePitch, level, crc32);

                        ResourcePack::BlobDesc blobDesc;
                        blobDesc.offset = GetNextAlignedFileOffset(f, compression, opD3D12Align->is_set());
                        blobDesc.compression = compression;
                        blobDesc.flags = opD3D12Align->is_set() ? RTXIO_SRC_FLAG_D3D12_ALIGNMENT : 0;
                        blobDesc.size = static_cast<uint32_t>(blobData.size());
                        blobDesc.crc32 = crc32;

                        blobDescs.emplace_back(blobDesc);

                        fwrite(blobData.data(), 1, blobData.size(), f);
                        ++blobIdx;
                    }
                }

                resourceDesc.tailBlobIdx = resourceDesc.numTailMips > 0 ? blobIdx : 0;
                const uint32_t blockExt = tinyddsloader::DDSFile::IsCompressed(dds.GetFormat()) ? 4 : 1;

                for (uint32_t arrayIdx = 0; arrayIdx < resourceDesc.arraySize; arrayIdx++)
                {
                    std::vector<uint8_t> tail;
                    for (uint32_t mipIdx = numLooseMips; mipIdx < resourceDesc.numMips; mipIdx++)
                    {
                        const uint32_t mipLevel = std::min<uint32_t>(mipIdx + topMip, resourceDesc.numMips);
                        const auto* imageData = dds.GetImageData(mipLevel, arrayIdx);

                        uint32_t height = (imageData->m_height + blockExt - 1) / blockExt;
                        height = std::max(height, 1u);

                        const size_t pitch = Align(imageData->m_memPitch, pitchAlignment);
                        const size_t layerSize = height * pitch;

                        const size_t layerOffset = tail.size();

                        tail.resize(Align<size_t>(layerOffset + layerSize, layerAlignment));

                        for (uint32_t y = 0; y < height; y++)
                        {
                            uint8_t* data = reinterpret_cast<uint8_t*>(imageData->m_mem);
                            memcpy(tail.data() + layerOffset + y * pitch,
                                data + y*imageData->m_memPitch, imageData->m_memPitch);
                        }
                    }

                    if (tail.empty())
                        continue;

                    uint32_t crc32;
                    auto blobData = compressBuffer(tail.data(), tail.size(), level, crc32);

                    ResourcePack::BlobDesc blobDesc;
                    blobDesc.offset = GetNextAlignedFileOffset(f, compression, opD3D12Align->is_set());
                    blobDesc.compression = compression;
                    blobDesc.flags = opD3D12Align->is_set() ? RTXIO_SRC_FLAG_D3D12_ALIGNMENT : 0;
                    blobDesc.size = static_cast<uint32_t>(blobData.size());
                    blobDesc.crc32 = crc32;

                    blobDescs.emplace_back(blobDesc);

                    fwrite(blobData.data(), 1, blobData.size(), f);
                    ++blobIdx;
                }
            }
            else
            {
                // package a raw buffer
                size_t uncompressedSize = 0;
                uint32_t crc32;
                auto blobData = compressFile(resourceFile.c_str(), uncompressedSize, level, crc32);

                if (blobData.empty())
                {
                    --n;
                    continue;
                }

                resourceDesc.type = ResourcePack::ResourceDesc::Type::BUFFER;
                resourceDesc.size = static_cast<uint32_t>(uncompressedSize);
                resourceDesc.baseBlobIdx = blobIdx;

                ResourcePack::BlobDesc blobDesc;
                blobDesc.offset = GetNextAlignedFileOffset(f, compression, false);
                blobDesc.compression = compression;
                blobDesc.flags = 0;
                blobDesc.size = static_cast<uint32_t>(blobData.size());
                blobDesc.crc32 = crc32;

                blobDescs.emplace_back(blobDesc);

                fwrite(blobData.data(), 1, blobData.size(), f);
                ++blobIdx;
            }

            resourceNames.insert(resourceNames.end(), resourceName.begin(), resourceName.end());
            resourceNames.push_back(0);

            resourceDesc.nameIdx = resIdx - startIdx;

            // Convert split size from MB to bytes for comparison
            const size_t splitSizeBytes = opSplitSize->value_or(~0ULL) * size_t(1024*1024);
            if (_ftelli64(f) > splitSizeBytes)
                break;
        }

        const uint32_t numResourcesPackaged = resIdx - startIdx;

        // scramble
        if (opScramble->is_set())
        {
            for (uint32_t n = 0; n < numResourcesPackaged; n++)
            {
                const uint32_t idx = rand() | (rand() << 10) + (rand() << 17);

                std::swap(resourceDescs[n], resourceDescs[idx % numResourcesPackaged]);
            }
        }

        ResourcePack::Header header;
        header.magic = ResourcePack::kMagic;
        header.version = ResourcePack::kVersion;
        header.dictOffset = _ftelli64(f);

        fwrite(&numResourcesPackaged, 2, 1, f);

        const uint32_t numBlobs = static_cast<uint32_t>(blobDescs.size());
        fwrite(&numBlobs, 2, 1, f);

        fwrite(resourceDescs.data(), sizeof(ResourcePack::ResourceDesc), numResourcesPackaged, f);
        fwrite(blobDescs.data(), sizeof(ResourcePack::BlobDesc), blobDescs.size(), f);
        fwrite(resourceNames.data(), 1, resourceNames.size(), f);

        fseek(f, 0, SEEK_SET);
        fwrite(&header, 1, sizeof(header), f);
        fclose(f);

        printf("%d resources packaged into %s.\n", numResourcesPackaged, outFileName.c_str());

        // Increment package index
        packageIndex++;
    }

    return 0;
}
