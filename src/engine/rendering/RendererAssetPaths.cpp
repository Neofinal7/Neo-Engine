#include "RendererAssetPaths.h"

#include "../common/EngineAppAssets.h"

#include <system_error>

namespace Neo::Engine::Internal
{
    std::filesystem::path ResolveRendererProjectAssetPath(const std::filesystem::path& contentRoot, const std::string& assetPath)
    {
        if (assetPath.empty())
        {
            return {};
        }

        std::filesystem::path path = std::filesystem::path(assetPath);
        if (path.is_absolute())
        {
            return path.lexically_normal();
        }

        if (contentRoot.empty())
        {
            return path.lexically_normal();
        }

        return (contentRoot / path).lexically_normal();
    }

    std::filesystem::path ResolveRendererOptimizedTexturePath(const std::filesystem::path& texturePath)
    {
        if (IsSourceTextureAssetPath(texturePath))
        {
            const std::filesystem::path optimizedPath = OptimizedTexturePathForSource(texturePath);
            std::error_code ec;
            if (std::filesystem::exists(optimizedPath, ec) && !ec)
            {
                return optimizedPath.lexically_normal();
            }
        }

        return texturePath.lexically_normal();
    }

    std::filesystem::path ResolveRendererImportedTexturePath(
        const std::filesystem::path& contentRoot,
        const std::filesystem::path& meshPath,
        const std::filesystem::path& candidate)
    {
        if (candidate.empty())
        {
            return {};
        }

        auto resolveExistingTexture = [](const std::filesystem::path& path) -> std::filesystem::path
            {
                if (path.empty())
                {
                    return {};
                }

                std::error_code ec;
                if (std::filesystem::exists(path, ec) && !ec)
                {
                    return path.lexically_normal();
                }

                if (IsSourceTextureAssetPath(path))
                {
                    const std::filesystem::path optimizedPath = OptimizedTexturePathForSource(path);
                    ec.clear();
                    if (std::filesystem::exists(optimizedPath, ec) && !ec)
                    {
                        return optimizedPath.lexically_normal();
                    }
                }

                return {};
            };

        if (const std::filesystem::path resolvedPath = resolveExistingTexture(candidate); !resolvedPath.empty())
        {
            return resolvedPath;
        }

        const std::filesystem::path meshSibling = meshPath.parent_path() / candidate;
        if (const std::filesystem::path resolvedPath = resolveExistingTexture(meshSibling); !resolvedPath.empty())
        {
            return resolvedPath;
        }

        const std::filesystem::path meshSiblingByFileName = meshPath.parent_path() / candidate.filename();
        if (const std::filesystem::path resolvedPath = resolveExistingTexture(meshSiblingByFileName); !resolvedPath.empty())
        {
            return resolvedPath;
        }

        const std::filesystem::path contentCandidate = contentRoot / candidate.filename();
        if (!contentRoot.empty())
        {
            if (const std::filesystem::path resolvedPath = resolveExistingTexture(contentCandidate); !resolvedPath.empty())
            {
                return resolvedPath;
            }
        }

        return {};
    }
}
