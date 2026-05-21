#include "MaterialShaderAssembly.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace Neo::Engine::Internal
{
    namespace
    {
        void ReplaceAll(std::string& text, std::string_view from, std::string_view to)
        {
            std::size_t position = 0;
            while ((position = text.find(from, position)) != std::string::npos)
            {
                text.replace(position, from.size(), to);
                position += to.size();
            }
        }

        std::string LoadRendererTextFile(std::string_view fileName)
        {
            const std::filesystem::path filePath = std::filesystem::path(__FILE__).parent_path() / std::filesystem::path(fileName);
            std::ifstream file(filePath, std::ios::binary);
            if (!file)
            {
                throw std::runtime_error("Failed to open renderer text file: " + filePath.generic_string());
            }

            return std::string(
                std::istreambuf_iterator<char>(file),
                std::istreambuf_iterator<char>());
        }
    }

    std::string BuildMaterialPixelShaderSourceText(std::string_view userShaderSource, std::uint32_t bindlessTextureDescriptorCount)
    {
        std::string upgradedUserShader(userShaderSource);

        ReplaceAll(upgradedUserShader, "baseColorTexture.Sample(materialSampler,", "SampleBaseColorTexture(");
        ReplaceAll(upgradedUserShader, "baseColorTexture.Sample(materialSampler, ", "SampleBaseColorTexture(");
        ReplaceAll(upgradedUserShader, "normalTexture.Sample(materialSampler,", "SampleNormalTexture(");
        ReplaceAll(upgradedUserShader, "normalTexture.Sample(materialSampler, ", "SampleNormalTexture(");
        ReplaceAll(upgradedUserShader, "metallicTexture.Sample(materialSampler,", "SampleMetallicTexture(");
        ReplaceAll(upgradedUserShader, "metallicTexture.Sample(materialSampler, ", "SampleMetallicTexture(");
        ReplaceAll(upgradedUserShader, "roughnessTexture.Sample(materialSampler,", "SampleRoughnessTexture(");
        ReplaceAll(upgradedUserShader, "roughnessTexture.Sample(materialSampler, ", "SampleRoughnessTexture(");
        ReplaceAll(upgradedUserShader, "specularTexture.Sample(materialSampler,", "SampleSpecularTexture(");
        ReplaceAll(upgradedUserShader, "specularTexture.Sample(materialSampler, ", "SampleSpecularTexture(");

        std::string source = LoadRendererTextFile("MaterialShaderHeader.hlsl");
        ReplaceAll(source, "{{BINDLESS_TEXTURE_DESCRIPTOR_COUNT}}", std::to_string(bindlessTextureDescriptorCount));
        ReplaceAll(source, "{{BINDLESS_TEXTURE_LAST_DESCRIPTOR_INDEX}}", std::to_string(bindlessTextureDescriptorCount - 1u));
        source += "\n\n";
        source += upgradedUserShader;
        source += "\n\n";
        source += LoadRendererTextFile("MaterialShaderOutput.hlsl");
        return source;
    }
}
