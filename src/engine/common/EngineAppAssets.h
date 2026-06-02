#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <Windows.h>

#include <neo/core/Assets.h>

namespace Neo::Engine::Internal
{
    enum class ContentCategory : int
    {
        All,
        Meshes,
        Textures,
        Audio,
        Data,
        Materials,
        Other
    };

    bool IsMeshAssetPath(const std::filesystem::path& path);
    bool IsSourceMeshAssetPath(const std::filesystem::path& path);
    std::filesystem::path NativeMeshPathForSource(const std::filesystem::path& sourcePath);
    std::filesystem::path ResolveAssetPath(const std::filesystem::path& contentRoot, const std::string& assetPath);
    std::filesystem::path ResolveRuntimeMeshPath(const std::filesystem::path& contentRoot, const std::string& assetPath);
    bool IsTextureAssetPath(const std::filesystem::path& path);
    bool IsSourceTextureAssetPath(const std::filesystem::path& path);
    std::filesystem::path OptimizedTexturePathForSource(const std::filesystem::path& sourcePath);
    bool LoadImageRgba8ForProcessing(
        const std::filesystem::path& texturePath,
        std::vector<std::uint8_t>& outPixels,
        UINT& outWidth,
        UINT& outHeight,
        std::string& outError);
    bool LoadHdrRgba32fForProcessing(
        const std::filesystem::path& texturePath,
        std::vector<float>& outPixels,
        UINT& outWidth,
        UINT& outHeight,
        std::string& outError);
    void DownsampleToMaxDimension(std::vector<std::uint8_t>& pixels, UINT& width, UINT& height, UINT maxDimension);
    UINT ExpectedMipCount(UINT width, UINT height);
    bool ReadDdsDxt1Header(const std::filesystem::path& texturePath, UINT& outWidth, UINT& outHeight, UINT& outMipCount);
    bool ReadTextureDimensionsForProcessing(const std::filesystem::path& texturePath, UINT& outWidth, UINT& outHeight);
    bool LoadDdsDxt1TopMipRgba8ForProcessing(
        const std::filesystem::path& texturePath,
        std::vector<std::uint8_t>& outPixels,
        UINT& outWidth,
        UINT& outHeight,
        std::string& outError);
    bool BuildDxt1Texture(const std::filesystem::path& sourcePath, std::filesystem::path& outOptimizedPath, std::string& outError);
    const char* DefaultPbrShaderTemplate();
    bool MatchesContentCategory(const Neo::Core::AssetRecord& asset, ContentCategory category);
#ifdef JPH_ENABLE_ASSERTS
    bool AssertFailedImpl(const char* expr, const char* message, const char* file, unsigned int line);
#endif
    uint32_t GetPhysicsThreadCount();
}
