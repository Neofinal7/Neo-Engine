#pragma once

#include <filesystem>
#include <string>

namespace Neo::Engine::Internal
{
    std::filesystem::path ResolveRendererProjectAssetPath(const std::filesystem::path& contentRoot, const std::string& assetPath);
    std::filesystem::path ResolveRendererOptimizedTexturePath(const std::filesystem::path& texturePath);
    std::filesystem::path ResolveRendererImportedTexturePath(
        const std::filesystem::path& contentRoot,
        const std::filesystem::path& meshPath,
        const std::filesystem::path& candidate);
}
