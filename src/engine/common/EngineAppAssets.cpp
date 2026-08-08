#include "EngineAppAssets.h"

#include "EngineAppCommon.h"
#include <neo/core/Log.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <new>
#include <string_view>
#include <thread>
#include <utility>

#include <wincodec.h>
#include <wrl/client.h>

#include <Jolt/Jolt.h>

using Microsoft::WRL::ComPtr;

namespace Neo::Engine::Internal
{
    namespace
    {
        constexpr UINT kMaximumProcessingTextureDimension = 16384u;
        constexpr std::uint64_t kMaximumProcessingTextureBytes = 256ull * 1024ull * 1024ull;

        class ScopedComInitialization
        {
        public:
            explicit ScopedComInitialization(DWORD model)
                : result_(CoInitializeEx(nullptr, model))
                , initialized_(SUCCEEDED(result_))
            {
            }

            ~ScopedComInitialization()
            {
                if (initialized_)
                {
                    CoUninitialize();
                }
            }

            bool IsUsable() const noexcept
            {
                return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE;
            }

        private:
            HRESULT result_ = E_FAIL;
            bool initialized_ = false;
        };
    }

bool IsMeshAssetPath(const std::filesystem::path& path)
    {
        static constexpr std::array<std::string_view, 2> kExtensions{ ".neo-mesh", ".mesh" };
        return PathExtensionIsAny(path, kExtensions);
    }

    bool IsSourceMeshAssetPath(const std::filesystem::path& path)
    {
        static constexpr std::array<std::string_view, 4> kExtensions{ ".obj", ".fbx", ".gltf", ".glb" };
        return PathExtensionIsAny(path, kExtensions);
    }

    std::filesystem::path NativeMeshPathForSource(const std::filesystem::path& sourcePath)
    {
        std::filesystem::path nativePath = sourcePath;
        nativePath.replace_extension(".neo-mesh");
        return nativePath;
    }

    std::filesystem::path ResolveAssetPath(const std::filesystem::path& contentRoot, const std::string& assetPath)
    {
        if (assetPath.empty())
        {
            return {};
        }

        std::filesystem::path path(assetPath);
        if (path.is_absolute())
        {
            return path.lexically_normal();
        }

        return contentRoot.empty() ? path.lexically_normal() : (contentRoot / path).lexically_normal();
    }

    std::filesystem::path ResolveRuntimeMeshPath(const std::filesystem::path& contentRoot, const std::string& assetPath)
    {
        const std::filesystem::path resolvedPath = ResolveAssetPath(contentRoot, assetPath);
        if (resolvedPath.empty() || !IsSourceMeshAssetPath(resolvedPath))
        {
            return resolvedPath;
        }

        const std::filesystem::path nativePath = NativeMeshPathForSource(resolvedPath).lexically_normal();
        return nativePath;
    }

    bool IsTextureAssetPath(const std::filesystem::path& path)
    {
        static constexpr std::array<std::string_view, 5> kExtensions{ ".png", ".jpg", ".jpeg", ".tga", ".dds" };
        return PathExtensionIsAny(path, kExtensions);
    }

    bool IsSourceTextureAssetPath(const std::filesystem::path& path)
    {
        static constexpr std::array<std::string_view, 5> kExtensions{ ".png", ".jpg", ".jpeg", ".tga", ".dds" };
        return PathExtensionIsAny(path, kExtensions);
    }

    std::filesystem::path OptimizedTexturePathForSource(const std::filesystem::path& sourcePath)
    {
        std::filesystem::path optimizedPath = sourcePath;
        optimizedPath.replace_extension(".dds");
        return optimizedPath;
    }

    std::uint16_t PackRgb565(std::uint8_t r, std::uint8_t g, std::uint8_t b)
    {
        return static_cast<std::uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    }

    std::array<std::uint8_t, 3> UnpackRgb565(std::uint16_t value)
    {
        const std::uint8_t r5 = static_cast<std::uint8_t>((value >> 11) & 0x1F);
        const std::uint8_t g6 = static_cast<std::uint8_t>((value >> 5) & 0x3F);
        const std::uint8_t b5 = static_cast<std::uint8_t>(value & 0x1F);
        return {
            static_cast<std::uint8_t>((r5 << 3) | (r5 >> 2)),
            static_cast<std::uint8_t>((g6 << 2) | (g6 >> 4)),
            static_cast<std::uint8_t>((b5 << 3) | (b5 >> 2))
        };
    }

    void WriteU32(std::ofstream& file, std::uint32_t value)
    {
        file.write(reinterpret_cast<const char*>(&value), sizeof(value));
    }

    bool LoadImageRgba8ForProcessing(
        const std::filesystem::path& texturePath,
        std::vector<std::uint8_t>& outPixels,
        UINT& outWidth,
        UINT& outHeight,
        std::string& outError)
    {
        NEO_LOG_DEBUGF("Assets", "Loading image for processing: %s.", texturePath.generic_string().c_str());
        ScopedComInitialization com(COINIT_APARTMENTTHREADED);
        if (!com.IsUsable())
        {
            outError = "Failed to initialize COM for texture processing.";
            return false;
        }

        ComPtr<IWICImagingFactory> wicFactory;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFactory));
        if (FAILED(hr))
        {
            outError = "Failed to initialize WIC for texture processing.";
            return false;
        }

        ComPtr<IWICBitmapDecoder> decoder;
        hr = wicFactory->CreateDecoderFromFilename(texturePath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
        if (FAILED(hr))
        {
            outError = "Failed to open texture: " + texturePath.generic_string();
            return false;
        }

        ComPtr<IWICBitmapFrameDecode> frame;
        hr = decoder->GetFrame(0, &frame);
        if (FAILED(hr))
        {
            outError = "Failed to decode texture frame: " + texturePath.generic_string();
            return false;
        }

        hr = frame->GetSize(&outWidth, &outHeight);
        if (FAILED(hr)
            || outWidth == 0
            || outHeight == 0
            || outWidth > kMaximumProcessingTextureDimension
            || outHeight > kMaximumProcessingTextureDimension
            || static_cast<std::uint64_t>(outWidth) > kMaximumProcessingTextureBytes / 4ull / static_cast<std::uint64_t>(outHeight))
        {
            outError = "Invalid texture dimensions: " + texturePath.generic_string();
            return false;
        }
        const std::uint64_t pixelCount = static_cast<std::uint64_t>(outWidth) * static_cast<std::uint64_t>(outHeight);
        const std::uint64_t pixelBytes = pixelCount * 4ull;

        ComPtr<IWICFormatConverter> converter;
        hr = wicFactory->CreateFormatConverter(&converter);
        if (FAILED(hr))
        {
            outError = "Failed to create WIC texture converter.";
            return false;
        }

        hr = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
        if (FAILED(hr))
        {
            outError = "Failed to convert texture to RGBA8: " + texturePath.generic_string();
            return false;
        }

        try
        {
            outPixels.resize(static_cast<std::size_t>(pixelBytes));
        }
        catch (const std::bad_alloc&)
        {
            outError = "Texture is too large to decode: " + texturePath.generic_string();
            return false;
        }
        hr = converter->CopyPixels(nullptr, outWidth * 4u, static_cast<UINT>(outPixels.size()), outPixels.data());
        if (FAILED(hr))
        {
            outError = "Failed to read texture pixels: " + texturePath.generic_string();
            return false;
        }

        NEO_LOG_INFOF("Assets", "Loaded image for processing: %s (%ux%u).", texturePath.generic_string().c_str(), outWidth, outHeight);
        return true;
    }

    bool LoadHdrRgba32fForProcessing(
        const std::filesystem::path& texturePath,
        std::vector<float>& outPixels,
        UINT& outWidth,
        UINT& outHeight,
        std::string& outError)
    {
        outPixels.clear();
        outWidth = 0;
        outHeight = 0;
        outError = "HDR texture import requires an HLSL-native image loader; legacy graph material support has been removed: " + texturePath.generic_string();
        NEO_LOG_ERROR("Assets", outError);
        return false;
    }

    void DownsampleToMaxDimension(std::vector<std::uint8_t>& pixels, UINT& width, UINT& height, UINT maxDimension)
    {
        if (width == 0 || height == 0 || maxDimension == 0 || (width <= maxDimension && height <= maxDimension))
        {
            return;
        }

        const float scale = std::min(static_cast<float>(maxDimension) / static_cast<float>(width), static_cast<float>(maxDimension) / static_cast<float>(height));
        const UINT newWidth = std::max(1u, static_cast<UINT>(std::floor(static_cast<float>(width) * scale)));
        const UINT newHeight = std::max(1u, static_cast<UINT>(std::floor(static_cast<float>(height) * scale)));
        std::vector<std::uint8_t> resized(static_cast<std::size_t>(newWidth) * static_cast<std::size_t>(newHeight) * 4u);

        for (UINT y = 0; y < newHeight; ++y)
        {
            const UINT sourceY = std::min(height - 1u, static_cast<UINT>((static_cast<std::uint64_t>(y) * height) / newHeight));
            for (UINT x = 0; x < newWidth; ++x)
            {
                const UINT sourceX = std::min(width - 1u, static_cast<UINT>((static_cast<std::uint64_t>(x) * width) / newWidth));
                const std::size_t sourceOffset = (static_cast<std::size_t>(sourceY) * width + sourceX) * 4u;
                const std::size_t destinationOffset = (static_cast<std::size_t>(y) * newWidth + x) * 4u;
                std::memcpy(resized.data() + destinationOffset, pixels.data() + sourceOffset, 4u);
            }
        }

        pixels = std::move(resized);
        width = newWidth;
        height = newHeight;
    }

    std::vector<std::uint8_t> DownsampleHalfRgba8(const std::vector<std::uint8_t>& pixels, UINT width, UINT height, UINT& outWidth, UINT& outHeight)
    {
        outWidth = std::max(1u, width / 2u);
        outHeight = std::max(1u, height / 2u);
        std::vector<std::uint8_t> resized(static_cast<std::size_t>(outWidth) * static_cast<std::size_t>(outHeight) * 4u);

        for (UINT y = 0; y < outHeight; ++y)
        {
            for (UINT x = 0; x < outWidth; ++x)
            {
                std::uint32_t rgba[4]{};
                std::uint32_t sampleCount = 0;
                for (UINT offsetY = 0; offsetY < 2; ++offsetY)
                {
                    const UINT sourceY = std::min(height - 1u, y * 2u + offsetY);
                    for (UINT offsetX = 0; offsetX < 2; ++offsetX)
                    {
                        const UINT sourceX = std::min(width - 1u, x * 2u + offsetX);
                        const std::size_t sourceOffset = (static_cast<std::size_t>(sourceY) * width + sourceX) * 4u;
                        rgba[0] += pixels[sourceOffset + 0];
                        rgba[1] += pixels[sourceOffset + 1];
                        rgba[2] += pixels[sourceOffset + 2];
                        rgba[3] += pixels[sourceOffset + 3];
                        ++sampleCount;
                    }
                }

                const std::size_t destinationOffset = (static_cast<std::size_t>(y) * outWidth + x) * 4u;
                resized[destinationOffset + 0] = static_cast<std::uint8_t>(rgba[0] / sampleCount);
                resized[destinationOffset + 1] = static_cast<std::uint8_t>(rgba[1] / sampleCount);
                resized[destinationOffset + 2] = static_cast<std::uint8_t>(rgba[2] / sampleCount);
                resized[destinationOffset + 3] = static_cast<std::uint8_t>(rgba[3] / sampleCount);
            }
        }

        return resized;
    }

    std::vector<std::uint8_t> EncodeBc1Blocks(const std::vector<std::uint8_t>& pixels, UINT width, UINT height)
    {
        const UINT blockColumns = (width + 3u) / 4u;
        const UINT blockRows = (height + 3u) / 4u;
        std::vector<std::uint8_t> output(static_cast<std::size_t>(blockColumns) * blockRows * 8u);

        for (UINT blockY = 0; blockY < blockRows; ++blockY)
        {
            for (UINT blockX = 0; blockX < blockColumns; ++blockX)
            {
                std::array<std::array<std::uint8_t, 3>, 16> colors{};
                std::array<std::uint8_t, 3> minColor{ 255, 255, 255 };
                std::array<std::uint8_t, 3> maxColor{ 0, 0, 0 };

                for (UINT y = 0; y < 4; ++y)
                {
                    const UINT sourceY = std::min(height - 1u, blockY * 4u + y);
                    for (UINT x = 0; x < 4; ++x)
                    {
                        const UINT sourceX = std::min(width - 1u, blockX * 4u + x);
                        const std::size_t sourceOffset = (static_cast<std::size_t>(sourceY) * width + sourceX) * 4u;
                        std::array<std::uint8_t, 3> color{ pixels[sourceOffset + 0], pixels[sourceOffset + 1], pixels[sourceOffset + 2] };
                        colors[y * 4u + x] = color;
                        for (std::size_t channel = 0; channel < 3; ++channel)
                        {
                            minColor[channel] = std::min(minColor[channel], color[channel]);
                            maxColor[channel] = std::max(maxColor[channel], color[channel]);
                        }
                    }
                }

                std::uint16_t color0 = PackRgb565(maxColor[0], maxColor[1], maxColor[2]);
                std::uint16_t color1 = PackRgb565(minColor[0], minColor[1], minColor[2]);
                if (color0 <= color1)
                {
                    std::swap(color0, color1);
                }

                std::array<std::array<std::uint8_t, 3>, 4> palette{};
                palette[0] = UnpackRgb565(color0);
                palette[1] = UnpackRgb565(color1);
                for (std::size_t channel = 0; channel < 3; ++channel)
                {
                    palette[2][channel] = static_cast<std::uint8_t>((2u * palette[0][channel] + palette[1][channel]) / 3u);
                    palette[3][channel] = static_cast<std::uint8_t>((palette[0][channel] + 2u * palette[1][channel]) / 3u);
                }

                std::uint32_t selectors = 0;
                for (std::size_t index = 0; index < colors.size(); ++index)
                {
                    std::uint32_t best = 0;
                    std::uint32_t bestDistance = UINT32_MAX;
                    for (std::uint32_t paletteIndex = 0; paletteIndex < 4; ++paletteIndex)
                    {
                        const int dr = static_cast<int>(colors[index][0]) - static_cast<int>(palette[paletteIndex][0]);
                        const int dg = static_cast<int>(colors[index][1]) - static_cast<int>(palette[paletteIndex][1]);
                        const int db = static_cast<int>(colors[index][2]) - static_cast<int>(palette[paletteIndex][2]);
                        const std::uint32_t distance = static_cast<std::uint32_t>(dr * dr + dg * dg + db * db);
                        if (distance < bestDistance)
                        {
                            bestDistance = distance;
                            best = paletteIndex;
                        }
                    }
                    selectors |= best << (index * 2u);
                }

                const std::size_t blockOffset = (static_cast<std::size_t>(blockY) * blockColumns + blockX) * 8u;
                output[blockOffset + 0] = static_cast<std::uint8_t>(color0 & 0xFFu);
                output[blockOffset + 1] = static_cast<std::uint8_t>((color0 >> 8) & 0xFFu);
                output[blockOffset + 2] = static_cast<std::uint8_t>(color1 & 0xFFu);
                output[blockOffset + 3] = static_cast<std::uint8_t>((color1 >> 8) & 0xFFu);
                std::memcpy(output.data() + blockOffset + 4, &selectors, sizeof(selectors));
            }
        }

        return output;
    }

    struct EncodedBc1Mip
    {
        UINT width = 0;
        UINT height = 0;
        std::vector<std::uint8_t> blocks{};
    };

    UINT ExpectedMipCount(UINT width, UINT height)
    {
        UINT count = 1;
        while (width > 1u || height > 1u)
        {
            width = std::max(1u, width / 2u);
            height = std::max(1u, height / 2u);
            ++count;
        }
        return count;
    }

    bool ReadDdsDxt1Header(const std::filesystem::path& texturePath, UINT& outWidth, UINT& outHeight, UINT& outMipCount)
    {
        std::ifstream file(texturePath, std::ios::binary);
        if (!file)
        {
            return false;
        }

        bool headerValid = true;
        auto readU32 = [&]() -> std::uint32_t
            {
                std::uint32_t value = 0;
                file.read(reinterpret_cast<char*>(&value), sizeof(value));
                if (!file)
                {
                    headerValid = false;
                }
                return value;
            };

        char magic[4]{};
        file.read(magic, sizeof(magic));
        if (std::strncmp(magic, "DDS ", 4) != 0 || readU32() != 124u)
        {
            return false;
        }

        (void)readU32();
        outHeight = readU32();
        outWidth = readU32();
        (void)readU32();
        (void)readU32();
        outMipCount = std::max(1u, readU32());
        for (int i = 0; i < 11; ++i) { (void)readU32(); }
        const std::uint32_t pixelFormatSize = readU32();
        const std::uint32_t pixelFlags = readU32();
        const std::uint32_t fourCc = readU32();
        return headerValid
            && file.good()
            && outWidth > 0
            && outHeight > 0
            && outWidth <= kMaximumProcessingTextureDimension
            && outHeight <= kMaximumProcessingTextureDimension
            && pixelFormatSize == 32u
            && (pixelFlags & 0x4u) != 0
            && fourCc == 0x31545844u
            && [&file, outWidth, outHeight, outMipCount]()
            {
                const UINT expectedMipCount = ExpectedMipCount(outWidth, outHeight);
                const UINT safeMipCount = std::max(1u, outMipCount);
                if (safeMipCount != expectedMipCount)
                {
                    return false;
                }

                std::uint64_t payloadBytes = 0;
                UINT mipWidth = outWidth;
                UINT mipHeight = outHeight;
                for (UINT mipIndex = 0; mipIndex < safeMipCount; ++mipIndex)
                {
                    const std::uint64_t blockBytes = static_cast<std::uint64_t>((mipWidth + 3u) / 4u)
                        * static_cast<std::uint64_t>((mipHeight + 3u) / 4u)
                        * 8ull;
                    if (blockBytes > kMaximumProcessingTextureBytes - payloadBytes)
                    {
                        return false;
                    }

                    payloadBytes += blockBytes;
                    mipWidth = std::max(1u, mipWidth / 2u);
                    mipHeight = std::max(1u, mipHeight / 2u);
                }

                file.clear();
                file.seekg(0, std::ios::end);
                const std::streampos fileEnd = file.tellg();
                if (fileEnd < std::streampos(128))
                {
                    return false;
                }

                return static_cast<std::uintmax_t>(fileEnd) - 128u >= payloadBytes;
            }();
    }

    bool ReadTextureDimensionsForProcessing(const std::filesystem::path& texturePath, UINT& outWidth, UINT& outHeight)
    {
        outWidth = 0;
        outHeight = 0;

        if (ToLowerAsciiCopy(texturePath.extension().generic_string()) == ".dds")
        {
            UINT mipCount = 0;
            return ReadDdsDxt1Header(texturePath, outWidth, outHeight, mipCount);
        }

        ScopedComInitialization com(COINIT_APARTMENTTHREADED);
        if (!com.IsUsable())
        {
            return false;
        }

        ComPtr<IWICImagingFactory> wicFactory;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFactory));
        if (FAILED(hr))
        {
            return false;
        }

        ComPtr<IWICBitmapDecoder> decoder;
        hr = wicFactory->CreateDecoderFromFilename(texturePath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
        if (FAILED(hr))
        {
            return false;
        }

        ComPtr<IWICBitmapFrameDecode> frame;
        hr = decoder->GetFrame(0, &frame);
        if (FAILED(hr))
        {
            return false;
        }

        hr = frame->GetSize(&outWidth, &outHeight);
        return SUCCEEDED(hr)
            && outWidth > 0
            && outHeight > 0
            && outWidth <= kMaximumProcessingTextureDimension
            && outHeight <= kMaximumProcessingTextureDimension
            && static_cast<std::uint64_t>(outWidth) * static_cast<std::uint64_t>(outHeight)
                <= kMaximumProcessingTextureBytes / 4ull;
    }

    bool LoadDdsDxt1TopMipRgba8ForProcessing(
        const std::filesystem::path& texturePath,
        std::vector<std::uint8_t>& outPixels,
        UINT& outWidth,
        UINT& outHeight,
        std::string& outError)
    {
        NEO_LOG_DEBUGF("Assets", "Loading DDS BC1 top mip for processing: %s.", texturePath.generic_string().c_str());
        UINT mipCount = 0;
        if (!ReadDdsDxt1Header(texturePath, outWidth, outHeight, mipCount))
        {
            outError = "Only DXT1/BC1 DDS textures can be rebuilt right now: " + texturePath.generic_string();
            return false;
        }

        std::ifstream file(texturePath, std::ios::binary);
        if (!file)
        {
            outError = "Failed to open DDS texture: " + texturePath.generic_string();
            return false;
        }

        file.seekg(128, std::ios::beg);
        const std::size_t blockColumns = (static_cast<std::size_t>(outWidth) + 3u) / 4u;
        const std::size_t blockRows = (static_cast<std::size_t>(outHeight) + 3u) / 4u;
        std::vector<std::uint8_t> blocks(blockColumns * blockRows * 8u);
        file.read(reinterpret_cast<char*>(blocks.data()), static_cast<std::streamsize>(blocks.size()));
        if (!file)
        {
            outError = "Failed to read DDS top mip: " + texturePath.generic_string();
            return false;
        }

        try
        {
            outPixels.assign(static_cast<std::size_t>(outWidth) * static_cast<std::size_t>(outHeight) * 4u, 255u);
        }
        catch (const std::bad_alloc&)
        {
            outError = "DDS texture is too large to decode: " + texturePath.generic_string();
            return false;
        }
        for (std::size_t blockY = 0; blockY < blockRows; ++blockY)
        {
            for (std::size_t blockX = 0; blockX < blockColumns; ++blockX)
            {
                const std::size_t blockOffset = (blockY * blockColumns + blockX) * 8u;
                const std::uint16_t color0 = static_cast<std::uint16_t>(blocks[blockOffset + 0] | (static_cast<std::uint16_t>(blocks[blockOffset + 1]) << 8u));
                const std::uint16_t color1 = static_cast<std::uint16_t>(blocks[blockOffset + 2] | (static_cast<std::uint16_t>(blocks[blockOffset + 3]) << 8u));
                std::uint32_t selectors = 0;
                std::memcpy(&selectors, blocks.data() + blockOffset + 4u, sizeof(selectors));

                std::array<std::array<std::uint8_t, 4>, 4> palette{};
                const std::array<std::uint8_t, 3> rgb0 = UnpackRgb565(color0);
                const std::array<std::uint8_t, 3> rgb1 = UnpackRgb565(color1);
                for (std::size_t channel = 0; channel < 3u; ++channel)
                {
                    palette[0][channel] = rgb0[channel];
                    palette[1][channel] = rgb1[channel];
                }
                palette[0][3] = 255u;
                palette[1][3] = 255u;
                if (color0 > color1)
                {
                    for (std::size_t channel = 0; channel < 3u; ++channel)
                    {
                        palette[2][channel] = static_cast<std::uint8_t>((2u * palette[0][channel] + palette[1][channel]) / 3u);
                        palette[3][channel] = static_cast<std::uint8_t>((palette[0][channel] + 2u * palette[1][channel]) / 3u);
                    }
                    palette[2][3] = 255u;
                    palette[3][3] = 255u;
                }
                else
                {
                    for (std::size_t channel = 0; channel < 3u; ++channel)
                    {
                        palette[2][channel] = static_cast<std::uint8_t>((palette[0][channel] + palette[1][channel]) / 2u);
                        palette[3][channel] = 0u;
                    }
                    palette[2][3] = 255u;
                    palette[3][3] = 0u;
                }

                for (std::size_t y = 0; y < 4u; ++y)
                {
                    for (std::size_t x = 0; x < 4u; ++x)
                    {
                        const std::size_t pixelX = blockX * 4u + x;
                        const std::size_t pixelY = blockY * 4u + y;
                        if (pixelX >= outWidth || pixelY >= outHeight)
                        {
                            continue;
                        }

                        const std::uint32_t selector = (selectors >> ((y * 4u + x) * 2u)) & 0x3u;
                        const std::size_t pixelOffset = (pixelY * static_cast<std::size_t>(outWidth) + pixelX) * 4u;
                        outPixels[pixelOffset + 0] = palette[selector][0];
                        outPixels[pixelOffset + 1] = palette[selector][1];
                        outPixels[pixelOffset + 2] = palette[selector][2];
                        outPixels[pixelOffset + 3] = palette[selector][3];
                    }
                }
            }
        }

        NEO_LOG_INFOF("Assets", "Loaded DDS BC1 top mip: %s (%ux%u, %u mip(s)).", texturePath.generic_string().c_str(), outWidth, outHeight, mipCount);
        return true;
    }

    bool WriteDdsDxt1(const std::filesystem::path& outputPath, UINT width, UINT height, const std::vector<EncodedBc1Mip>& mips, std::string& outError)
    {
        std::ofstream file(outputPath, std::ios::binary | std::ios::trunc);
        if (!file)
        {
            outError = "Failed to write optimized texture: " + outputPath.generic_string();
            NEO_LOG_ERROR("Assets", outError);
            return false;
        }

        std::size_t topMipBytes = mips.empty() ? 0 : mips.front().blocks.size();
        file.write("DDS ", 4);
        WriteU32(file, 124u);
        WriteU32(file, 0x000A100Fu);
        WriteU32(file, height);
        WriteU32(file, width);
        WriteU32(file, static_cast<std::uint32_t>(topMipBytes));
        WriteU32(file, 0u);
        WriteU32(file, static_cast<std::uint32_t>(std::max<std::size_t>(1u, mips.size())));
        for (int i = 0; i < 11; ++i) { WriteU32(file, 0u); }
        WriteU32(file, 32u);
        WriteU32(file, 0x00000004u);
        WriteU32(file, 0x31545844u);
        WriteU32(file, 0u);
        WriteU32(file, 0u);
        WriteU32(file, 0u);
        WriteU32(file, 0u);
        WriteU32(file, 0u);
        WriteU32(file, 0x00401008u);
        WriteU32(file, 0x00000008u);
        WriteU32(file, 0u);
        WriteU32(file, 0u);
        WriteU32(file, 0u);
        for (const EncodedBc1Mip& mip : mips)
        {
            file.write(reinterpret_cast<const char*>(mip.blocks.data()), static_cast<std::streamsize>(mip.blocks.size()));
        }
        const bool wroteFile = static_cast<bool>(file);
        if (wroteFile)
        {
            NEO_LOG_INFOF("Assets", "Wrote optimized texture: %s (%ux%u, %zu mip(s)).", outputPath.generic_string().c_str(), width, height, mips.size());
        }
        else
        {
            outError = "Failed while writing optimized texture: " + outputPath.generic_string();
            NEO_LOG_ERROR("Assets", outError);
        }
        return wroteFile;
    }

    bool BuildDxt1Texture(const std::filesystem::path& sourcePath, std::filesystem::path& outOptimizedPath, std::string& outError)
    {
        NEO_LOG_INFOF("Assets", "Building optimized BC1 texture from: %s.", sourcePath.generic_string().c_str());
        if (!IsSourceTextureAssetPath(sourcePath))
        {
            return false;
        }

        if (ToLowerAsciiCopy(sourcePath.extension().generic_string()) == ".dds")
        {
            // OptimizedTexturePathForSource(.dds) resolves to the input path.
            // Never truncate an existing compressed source while attempting an
            // in-place rebuild.
            outError = "DDS textures are already in the optimized format: " + sourcePath.generic_string();
            return false;
        }

        std::vector<std::uint8_t> pixels;
        UINT width = 0;
        UINT height = 0;
        const std::string extension = ToLowerAsciiCopy(sourcePath.extension().generic_string());
        if (extension == ".dds")
        {
            if (!LoadDdsDxt1TopMipRgba8ForProcessing(sourcePath, pixels, width, height, outError))
            {
                return false;
            }
        }
        else if (!LoadImageRgba8ForProcessing(sourcePath, pixels, width, height, outError))
        {
            return false;
        }

        std::vector<EncodedBc1Mip> mips;
        std::vector<std::uint8_t> mipPixels = pixels;
        UINT mipWidth = width;
        UINT mipHeight = height;
        while (true)
        {
            EncodedBc1Mip mip{};
            mip.width = mipWidth;
            mip.height = mipHeight;
            mip.blocks = EncodeBc1Blocks(mipPixels, mipWidth, mipHeight);
            mips.push_back(std::move(mip));

            if (mipWidth == 1u && mipHeight == 1u)
            {
                break;
            }

            UINT nextWidth = 1;
            UINT nextHeight = 1;
            mipPixels = DownsampleHalfRgba8(mipPixels, mipWidth, mipHeight, nextWidth, nextHeight);
            mipWidth = nextWidth;
            mipHeight = nextHeight;
        }

        outOptimizedPath = OptimizedTexturePathForSource(sourcePath);
        const bool built = WriteDdsDxt1(outOptimizedPath, width, height, mips, outError);
        if (!built)
        {
            NEO_LOG_ERRORF("Assets", "Texture optimization failed for %s: %s.", sourcePath.generic_string().c_str(), outError.c_str());
        }
        return built;
    }

    const char* DefaultPbrShaderTemplate()
    {
        return R"(MaterialSurface EvaluateMaterial(MaterialInput input)
{
    MaterialSurface surface = DefaultMaterialSurface(input);
    // Leave values linear and scene-referred here; the renderer will expose
    // this result to exposure and tonemapping later in the pipeline.
    return surface;
}
)";
    }

    bool MatchesContentCategory(const Neo::Core::AssetRecord& asset, ContentCategory category)
    {
        switch (category)
        {
        case ContentCategory::All:
            return true;
        case ContentCategory::Meshes:
            return asset.type == "Mesh" || asset.type == "Source Mesh";
        case ContentCategory::Textures:
            return asset.type == "Texture";
        case ContentCategory::Audio:
            return asset.type == "Audio";
        case ContentCategory::Data:
            return asset.type == "Data";
        case ContentCategory::Materials:
            return asset.type == "Material" || asset.type == "Shader";
        case ContentCategory::Other:
            return asset.type == "File";
        default:
            return true;
        }
    }

#ifdef JPH_ENABLE_ASSERTS
    bool AssertFailedImpl(const char* expr, const char* message, const char* file, unsigned int line)
    {
        std::string output = file;
        output += ":";
        output += std::to_string(line);
        output += ": (";
        output += expr;
        output += ") ";
        if (message != nullptr)
        {
            output += message;
        }
        NEO_LOG_CRITICAL("Physics", output);
        return true;
    }
#endif

    uint32_t GetPhysicsThreadCount()
    {
        const unsigned int hardwareThreads = std::thread::hardware_concurrency();
        if (hardwareThreads > 1)
        {
            return hardwareThreads - 1;
        }
        return 1;
    }

}

