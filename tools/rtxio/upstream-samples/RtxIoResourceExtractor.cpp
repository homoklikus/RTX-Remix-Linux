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

#include <stdio.h>
#include <inttypes.h>
#include <algorithm>
#include <chrono>
#include <atomic>
#include <thread>
#include <filesystem>
#include <direct.h>
#include <unordered_set>
#include <mutex>

#include "common/ResourcePack.h"

#define TINYDDSLOADER_IMPLEMENTATION
#include "tinyddsloader/tinyddsloader.h"

#include "common/DxgiToVulkan.h"
#include "popl/popl.hpp"

#include <rtxio/rtxioCompression.h>

#ifndef WIN32
#define _ftelli64 ftello
#endif

static const uint32_t kMaxWorkers = 32;

static std::mutex GGlobalMutex;
static std::string GOutputFolder = "";
static bool GOverwrite = false;
static bool GBreakOnFailure = false;
static bool GCheckCrc32 = false;
static std::atomic_uint64_t GTotalUncompressed;

static inline uint64_t NowCountUs()
{
    const auto now = std::chrono::system_clock::now();
    return std::chrono::nanoseconds(now.time_since_epoch()).count() / 1000;
}

static std::vector<uint8_t> uncompressBlob(ResourcePack& resPack,
    uint32_t blobIdx, size_t dataSize)
{
    auto blobDesc = resPack.GetDataBlobDesc(blobIdx);

    if (!blobDesc)
        return {};

    std::vector<uint8_t> compressed(blobDesc->size);

    const size_t readSize = resPack.ReadDataBlob(blobIdx, compressed.data(),
        compressed.size());

    if (readSize != compressed.size())
    {
        printf("Read failed! Got: %zd bytes, expected: %zd bytes.\n",
            compressed.size(), readSize);

        if (GBreakOnFailure)
            exit(-1);
    }

    // No compression case
    if (blobDesc->compression == 0)
        return compressed;

    std::vector<uint8_t> uncompressed(dataSize);

    if (!rtxioDecompress(uncompressed.data(), dataSize, compressed.data(),
        compressed.size(), 4))
    {
        printf("Decompression failed!\n");

        if (GBreakOnFailure)
            exit(-1);

        return uncompressed;
    }

    if (GCheckCrc32)
    {
        const uint32_t crc32 = rtxioCrc32(0, uncompressed.data(), dataSize);

        if (crc32 != blobDesc->crc32)
        {
            printf("CRC32 failed! Got: %x, expected: %x\n",
                crc32, blobDesc->crc32);

            if (GBreakOnFailure)
                exit(-1);
        }
    }

    GTotalUncompressed += uncompressed.size();

    return uncompressed;
}

static tinyddsloader::DDSFile::DXGIFormat findDxgiFormat(uint32_t vkFormat)
{
    uint32_t dxgiFormat = 0;

    for (const auto& desc : s_dxgiFormat2VkFormatDesc)
    {
        if (desc.format == vkFormat)
        {
            switch ((tinyddsloader::DDSFile::DXGIFormat)dxgiFormat)
            {
            case tinyddsloader::DDSFile::DXGIFormat::BC7_Typeless:
                return tinyddsloader::DDSFile::DXGIFormat::BC7_UNorm;
            case tinyddsloader::DDSFile::DXGIFormat::BC6H_Typeless:
                return tinyddsloader::DDSFile::DXGIFormat::BC6H_UF16;
            case tinyddsloader::DDSFile::DXGIFormat::BC5_Typeless:
                return tinyddsloader::DDSFile::DXGIFormat::BC5_UNorm;
            case tinyddsloader::DDSFile::DXGIFormat::BC4_Typeless:
                return tinyddsloader::DDSFile::DXGIFormat::BC4_UNorm;
            case tinyddsloader::DDSFile::DXGIFormat::BC3_Typeless:
                return tinyddsloader::DDSFile::DXGIFormat::BC3_UNorm;
            case tinyddsloader::DDSFile::DXGIFormat::BC2_Typeless:
                return tinyddsloader::DDSFile::DXGIFormat::BC2_UNorm;
            case tinyddsloader::DDSFile::DXGIFormat::BC1_Typeless:
                return tinyddsloader::DDSFile::DXGIFormat::BC1_UNorm;
            }
            return (tinyddsloader::DDSFile::DXGIFormat)dxgiFormat;
        }
        ++dxgiFormat;
    }

    return tinyddsloader::DDSFile::DXGIFormat::Unknown;
}

template<typename T>
void append(std::vector<uint8_t>& data, T& obj)
{
    const size_t pos = data.size();
    data.resize(pos + sizeof(T));
    new (data.data() + pos) T(obj);
}

template<>
void append(std::vector<uint8_t>& data, const std::vector<uint8_t>& obj)
{
    const size_t pos = data.size();
    data.resize(pos + obj.size());
    memcpy(data.data() + pos, obj.data(), obj.size());
}

static void writeDDSHeader(std::vector<uint8_t>& data,
    const ResourcePack::ResourceDesc* desc)
{
    using namespace tinyddsloader;

    auto dxgiFormat = findDxgiFormat(desc->format);

    uint32_t numBytes, rowBytes, numRows;
    tinyddsloader::DDSFile::GetImageInfo(desc->width, desc->height,
        dxgiFormat, &numBytes, &rowBytes, &numRows);

    DDSFile::Header header{};
    DDSFile::HeaderDXT10 header10{};

    header.m_size = sizeof(header);
    header.m_flags |= uint32_t(DDSFile::HeaderFlagBits::Texture);
    header.m_height = desc->height;
    header.m_width = desc->width;
    header.m_pitchOrLinerSize = numBytes;
    header.m_depth = desc->depth;
    header.m_mipMapCount = desc->numMips;

    header.m_pixelFormat.m_size = sizeof(DDSFile::PixelFormat);
    header.m_pixelFormat.m_flags = uint32_t(DDSFile::PixelFormatFlagBits::FourCC);
    header.m_pixelFormat.m_fourCC = DDSFile::MakeFourCC('D', 'X', '1', '0');

    header10.m_arraySize = desc->arraySize;
    header10.m_format = dxgiFormat;
    header10.m_miscFlag2 = 1;

    switch (desc->type)
    {
    case ResourcePack::ResourceDesc::Type::TEXTURE_1D:
        header10.m_resourceDimension = DDSFile::TextureDimension::Texture1D;
        break;
    case ResourcePack::ResourceDesc::Type::TEXTURE_2D:
        header10.m_resourceDimension = DDSFile::TextureDimension::Texture2D;
        break;
    case ResourcePack::ResourceDesc::Type::TEXTURE_3D:
        header10.m_resourceDimension = DDSFile::TextureDimension::Texture3D;
        header.m_flags |= uint32_t(DDSFile::HeaderFlagBits::Volume);
        break;
    case ResourcePack::ResourceDesc::Type::TEXTURE_CUBE:
        header10.m_resourceDimension = DDSFile::TextureDimension::Texture2D;
        header10.m_miscFlag |= uint32_t(DDSFile::DXT10MiscFlagBits::TextureCube);
        header.m_caps2 |= uint32_t(DDSFile::HeaderCaps2FlagBits::CubemapAllFaces);
        break;
    };

    header.m_flags |= desc->numMips > 1 ? uint32_t(DDSFile::HeaderFlagBits::Mipmap) : 0;
    header.m_flags |= uint32_t(DDSFile::HeaderFlagBits::LinearSize);

    const uint32_t kDDSFileSignature = 0x20534444;
    append(data, kDDSFileSignature);
    append(data, header);
    append(data, header10);
}

static std::filesystem::path makeFullPath(const std::string& filename)
{
    std::filesystem::path path(filename);
    std::list<std::filesystem::path> splitPaths;

    // Make the full path
    std::filesystem::path fullPath = GOutputFolder / path;

    // Skip filename
    path = fullPath.parent_path();
    {
        static std::unordered_set<std::string> uniquePaths;
        const std::string pathStr = path.string();

        std::lock_guard<std::mutex> _(GGlobalMutex);

        if (uniquePaths.count(pathStr) > 0)
            return fullPath;

        uniquePaths.insert(pathStr);
    }

    // Split path
    while (!path.empty())
    {
        splitPaths.push_back(path);

        auto parentPath = path.parent_path();
        if (parentPath.root_path() == parentPath)
            break;

        path = std::move(parentPath);
    }

    // Create folder tree structure
    for (auto it = splitPaths.rbegin(); it != splitPaths.rend(); ++it)
    {
        int result = _mkdir(it->string().c_str());

        if (result != 0 && errno != EEXIST)
        {
            printf("Unable to create folder: %s\n", it->string().c_str());

            if (GBreakOnFailure)
                exit(-1);
        }
    }

    return fullPath;
}

static void writeFile(const std::string& filename, const std::vector<uint8_t>& data)
{
    const auto fullPath = makeFullPath(filename);

    if (FILE* f = fopen(fullPath.string().c_str(), GOverwrite ? "wb" : "wbx"))
    {
        fwrite(data.data(), 1, data.size(), f);
        fclose(f);
    }
    else
    {
        printf("Unable to open: %s\n", filename.c_str());

        if (!GOverwrite && errno == EEXIST)
            printf("File exists!\n");

        if (GBreakOnFailure)
            exit(-1);
    }
}

static void ExtractJob(ResourcePack& resPack, std::atomic_uint32_t& resourceIdx)
{
    std::vector<uint8_t> resourceData;

    while (true)
    {
        const uint32_t localResourceIdx = resourceIdx++;

        if (localResourceIdx >= resPack.GetNumResources())
            break;

        auto resourceDesc = resPack.GetResourceDesc(localResourceIdx);
        auto resourceName = resPack.GetResourceName(localResourceIdx);

        printf("Extracting %s.\n", resourceName.c_str());

        if (resourceDesc->type == ResourcePack::ResourceDesc::Type::BUFFER)
        {
            resourceData = uncompressBlob(resPack, resourceDesc->baseBlobIdx, resourceDesc->size);
        }
        else if (resourceDesc->type == ResourcePack::ResourceDesc::Type::TEXTURE_2D)
        {
            writeDDSHeader(resourceData, resourceDesc);

            auto dxgiFormat = findDxgiFormat(resourceDesc->format);

            const uint32_t numLooseMips = resourceDesc->numMips - resourceDesc->numTailMips;
            for (uint32_t slice = 0; slice < resourceDesc->arraySize; slice++)
            {
                // read every loose mip level
                for (uint32_t mip = 0; mip < numLooseMips; mip++)
                {
                    const uint32_t blobIndex = resourceDesc->baseBlobIdx +
                        mip + slice * numLooseMips;

                    uint32_t numBytes, rowBytes, numRows;
                    tinyddsloader::DDSFile::GetImageInfo(resourceDesc->width >> mip,
                         resourceDesc->height >> mip, dxgiFormat, &numBytes, &rowBytes, &numRows);

                    const auto data = uncompressBlob(resPack, blobIndex, numBytes);
                    append(resourceData, data);
                }
            }

            // read tail blob
            if (numLooseMips < resourceDesc->numMips)
            {
                for (uint32_t slice = 0; slice < resourceDesc->arraySize; slice++)
                {
                    size_t tailSize = 0;
                    for (uint32_t mip = numLooseMips; mip < resourceDesc->numMips; mip++)
                    {
                        const uint32_t width = std::max(1, resourceDesc->width >> mip);
                        const uint32_t height = std::max(1, resourceDesc->height >> mip);

                        uint32_t numBytes, rowBytes, numRows;
                        tinyddsloader::DDSFile::GetImageInfo(width, height, dxgiFormat,
                             &numBytes, &rowBytes, &numRows);

                        tailSize += numBytes;
                    }

                    const auto data = uncompressBlob(resPack, resourceDesc->tailBlobIdx, tailSize);
                    append(resourceData, data);
                }
            }
        }
        else
        {
            printf("Unsupported resource type: %s", resourceName.c_str());

            if (GBreakOnFailure)
                exit(-1);
        }

        if (!resourceData.empty())
        {
            writeFile(resourceName, resourceData);
            resourceData.clear();
        }
    }
}

static bool ExtractResourcePack(ResourcePack& resPack, uint32_t numWorkers)
{
    const uint64_t startTimeUs = NowCountUs();

    numWorkers = std::min(kMaxWorkers, std::min(numWorkers,
        std::thread::hardware_concurrency()));

    std::atomic_uint32_t resourceIdx = 0;

    std::thread workers[kMaxWorkers];
    uint32_t jobIdx = 0;
    while (jobIdx < numWorkers - 1)
    {
        auto& resourceJob = workers[jobIdx++];

        // File seek and read operations are not threadsafe.
        // We need to clone the resource pack to have
        // a unique file handle per thread.
        ResourcePack resPackClone = resPack;

        resourceJob = std::thread(
            [resPackClone, &resourceIdx]() mutable
            {
                ExtractJob(resPackClone, resourceIdx);
            });
    }

    ExtractJob(resPack, resourceIdx);

    for (auto& resourceJob : workers)
    {
        if (resourceJob.joinable())
            resourceJob.join();
    }

    const uint64_t totalTimeUs = NowCountUs() - startTimeUs;

    printf("%d resources processed.\n", resPack.GetNumResources());
    printf("Total size: %zd MB.\n", GTotalUncompressed.load() / 1000 / 1000);
    printf("Decompression throughput: %0.2f MB/s.\n",
        static_cast<double>(GTotalUncompressed.load()) / totalTimeUs);

    return true;
}

int main(int argc, char* argv[])
{
    popl::OptionParser op("Options");
    auto opHelp = op.add<popl::Switch>("h", "help", "Show this help.");
    auto opNumThreads = op.add<popl::Value<uint32_t>, popl::Attribute::optional>("t", "threads",
        "[optional] arg - Number of worker threads (default 4).");
    auto opOutputFolder = op.add<popl::Value<std::string>, popl::Attribute::optional>("o", "",
        "[optional] arg - Output folder name.");
    auto opCrc32 = op.add<popl::Switch, popl::Attribute::optional>("", "crc32",
        "[optional] Verify the checksums.");
    auto opOverwrite = op.add<popl::Switch, popl::Attribute::optional>("", "force",
        "[optional] Force overwrite files in the destination.");
    auto opBreak = op.add<popl::Switch, popl::Attribute::optional>("", "break",
        "[optional] Break on a failure.");

    try
    {
        op.parse(argc, argv);
    }
    catch (...)
    {
        std::cout << "Unable to parse command line\n";
        return -1;
    }

    if (op.non_option_args().empty() || opHelp->is_set())
    {
        if (!opHelp->is_set())
            std::cout << "Please provide package file name.\n";

        std::cout << "Usage: \n  RtxIoResourceExtractor.exe [options] <package_file>\n\n";
        std::cout << op << "\n";
        return -1;
    }

    GOutputFolder = opOutputFolder.get()->value_or("");
    GBreakOnFailure = opBreak->is_set();
    GOverwrite = opOverwrite->is_set();
    GCheckCrc32 = opCrc32->is_set();

    const std::string resourcePackName = op.non_option_args()[0];

    ResourcePack resPack(resourcePackName.c_str());
    if (!resPack.Init())
    {
        printf("Unable to open resource package file %s\n", resourcePackName.c_str());
        return -1;
    }

    resPack.CloseFileHandle();

    ExtractResourcePack(resPack, opNumThreads->value_or(4));

    return 0;
}
