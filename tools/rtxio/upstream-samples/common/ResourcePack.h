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
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <memory>
#include <string>
#include <vector>

#ifdef WIN32
#define fseek64 _fseeki64
#define ftell64 _ftelli64
#else
#define fseek64 fseeko64
#define ftell64 ftello64
#define fopen_s(pFile,filename,mode) (((*(pFile))=fopen((filename),(mode)))==NULL)
#endif

// A trivial resource package file container
class ResourcePack
{
public:
    static constexpr uint32_t kMagic = 0xbaadd00d;
    static constexpr uint32_t kVersion = 1;

    struct Header
    {
        uint32_t magic;
        uint32_t version;
        uint64_t dictOffset;
    };

    struct ResourceDesc
    {
        enum class Type : uint8_t
        {
            UNKNOWN,
            TEXTURE_1D,
            TEXTURE_2D,
            TEXTURE_3D,
            TEXTURE_CUBE,
            BUFFER,
        };

        uint16_t nameIdx;

        Type type;
        uint8_t format;

        union
        {
            uint32_t size;
            struct
            {
                uint16_t width;
                uint16_t height;
            };
        };
        uint16_t depth;

        uint16_t numMips;
        uint16_t numTailMips;
        uint16_t arraySize;

        uint16_t baseBlobIdx;
        uint16_t tailBlobIdx;
    };

    static_assert(sizeof(ResourceDesc) == 20, "Resource description structure size overrun!");

    struct BlobDesc
    {
        uint64_t offset : 40;
        uint64_t compression : 8;
        uint64_t flags : 8;

        uint32_t size;
        uint32_t crc32;
    };

    static_assert(sizeof(BlobDesc) == 16, "Blob description structure size overrun!");

    ResourcePack() = default;
    explicit ResourcePack(const char* filename)
    : m_filename{ filename }
    {}

    ~ResourcePack()
    {
        CloseFileHandle();
    }

    bool Init(const char* filename=nullptr)
    {
        if (m_filename.empty() && nullptr == filename)
            return false;

        CloseFileHandle();

        if (m_filename.empty() && nullptr != filename)
            m_filename = filename;

        if (OpenFileHandle())
        {
            Header header{0};
            if (sizeof(header) != fread(&header, 1, sizeof(header), m_handle))
                return false;

            if (header.magic != kMagic || header.version != kVersion)
                return false;

            if (0 != fseek64(m_handle, header.dictOffset, SEEK_SET))
                return false;

            if (1 != fread(&m_numResources, 2, 1, m_handle))
                return false;

            if (1 != fread(&m_numBlobs, 2, 1, m_handle))
                return false;

            const size_t dictSize =
                m_numResources*sizeof(ResourceDesc) + m_numBlobs*sizeof(BlobDesc);

            m_rawDict.resize(dictSize);

            if (dictSize != fread(m_rawDict.data(), 1, dictSize, m_handle))
            {
                return false;
            }

            size_t nameTableOffset = ftell64(m_handle);
            fseek64(m_handle, 0, SEEK_END);
            size_t nameTableSize = ftell64(m_handle) - nameTableOffset;
            fseek64(m_handle, nameTableOffset, SEEK_SET);

            std::unique_ptr<char[]> names(new char[nameTableSize]);

            if (1 != fread(names.get(), nameTableSize, 1, m_handle))
            {
                return false;
            }

            CloseFileHandle();

            auto namesPtr = names.get();
            for (uint32_t n = 0; n < m_numResources; n++)
            {
                m_names.push_back(namesPtr);
                namesPtr += strlen(namesPtr) + 1;
            }

            {
                // Resource packager had a bug where resource name index might be global
                // between multiple packages. Iterate over the resources and patch
                // name indexes if needed.
                uint16_t minNameIdx = ~0;
                for (uint32_t n = 0; n < m_numResources; n++)
                {
                    minNameIdx = std::min(minNameIdx, GetResourceDesc(n)->nameIdx);
                }

                // Patch name indexes if needed.
                for (uint32_t n = 0; n < m_numResources && minNameIdx > 0; n++)
                {
                    auto desc = const_cast<ResourceDesc*>(GetResourceDesc(n));
                    desc->nameIdx -= minNameIdx;
                }
            }

            return true;
        }

        return false;
    }

    bool OpenFileHandle()
    {
        if (nullptr == m_handle)
        {
            if (0 != fopen_s(&m_handle, m_filename.c_str(), "rb"))
            {
                printf("Unable to open %s\n", m_filename.c_str());
            }
        }

        return nullptr != m_handle;
    }

    void CloseFileHandle()
    {
        if (m_handle)
        {
            fclose(m_handle);
            m_handle = nullptr;
        }
    }

    uint32_t GetNumResources() const
    {
        return m_numResources;
    }

    const ResourceDesc* GetResourceDesc(uint32_t idx) const
    {
        if (m_rawDict.empty() || idx >= m_numResources)
            return nullptr;

        const size_t offs = idx*sizeof(ResourceDesc);

        return reinterpret_cast<const ResourceDesc*>(m_rawDict.data() + offs);
    }

    const BlobDesc* GetDataBlobDesc(uint32_t idx) const
    {
        if (m_rawDict.empty() || idx >= m_numBlobs)
            return nullptr;

        const size_t offs = m_numResources*sizeof(ResourceDesc) +
            idx*sizeof(BlobDesc);

        return reinterpret_cast<const BlobDesc*>(m_rawDict.data() + offs);
    }

    size_t ReadDataBlob(uint32_t idx, void* out, size_t outSize)
    {
        if (auto blobDesc = GetDataBlobDesc(idx))
        {
            if (outSize < blobDesc->size)
                return 0;

            if (!OpenFileHandle())
                return 0;

            if (0 == fseek64(m_handle, blobDesc->offset, SEEK_SET))
                return fread(out, 1, blobDesc->size, m_handle);
        }

        return 0;
    }

    size_t GetDataSize()
    {
        if (!OpenFileHandle())
            return 0;

        if (m_handle && 0 == fseek64(m_handle, 0, SEEK_SET))
        {
            Header header{ 0 };
            if (0 == fread(&header, 1, sizeof(header), m_handle))
                return 0;

            return header.dictOffset;
        }

        return 0;
    }

    const std::string& GetFilename() const
    {
        return m_filename;
    }

    const std::string& GetResourceName(uint32_t idx) const
    {
        static std::string kUnknown("unknown");

        if (auto desc = GetResourceDesc(idx))
        {
            return desc->nameIdx < m_names.size()
                ? m_names[desc->nameIdx]
                : kUnknown;
        }

        return kUnknown;
    }

private:
    std::string m_filename;
    FILE* m_handle = nullptr;

    uint32_t m_numResources = 0;
    uint32_t m_numBlobs = 0;

    std::vector<uint8_t> m_rawDict;
    std::vector<std::string> m_names;
};

#undef fseek64
#ifndef WIN32
#undef fopen_s
#endif
