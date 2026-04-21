#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Neo::Assets
{
    struct ImportedVertex
    {
        std::array<float, 3> position{};
        std::array<float, 3> normal{};
        std::array<float, 4> tangent{};
        std::array<float, 2> uv{};
    };

    struct ImportedTextureSet
    {
        std::filesystem::path baseColor{};
        std::filesystem::path normal{};
        std::filesystem::path metallic{};
        std::filesystem::path roughness{};
        std::filesystem::path specular{};
    };

    struct ImportedMaterial
    {
        std::string name{};
        std::array<float, 4> baseColorFactor{ 1.0f, 1.0f, 1.0f, 1.0f };
        float metallicFactor = 0.0f;
        float roughnessFactor = 1.0f;
        float specularFactor = 0.5f;
        ImportedTextureSet textures{};
    };

    struct ImportedSubmesh
    {
        std::vector<ImportedVertex> vertices{};
        std::vector<std::uint32_t> indices{};
        std::size_t materialIndex = 0;
    };

    struct ImportedModel
    {
        std::vector<ImportedMaterial> materials{};
        std::vector<ImportedSubmesh> submeshes{};
    };

    bool LoadModel(const std::filesystem::path& sourcePath, ImportedModel& outModel, std::string& outError);
    bool SaveNativeModel(const std::filesystem::path& destinationPath, const ImportedModel& model, std::string& outError);
    bool ConvertToNativeModel(const std::filesystem::path& sourcePath, const std::filesystem::path& destinationPath, std::string& outError);
    bool IsOptimizedNativeModel(const std::filesystem::path& sourcePath);
    std::vector<std::filesystem::path> CollectReferencedTexturePaths(const std::filesystem::path& sourcePath, std::string& outError);
}
