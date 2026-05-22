#pragma once

#include "HlslMaterialAsset.h"

#include <filesystem>

#include <imgui.h>

class HlslMaterialEditorSession
{
public:
    bool Open(const std::filesystem::path& materialPath, const std::filesystem::path&)
    {
        materialPath_ = std::filesystem::absolute(materialPath);
        open_ = true;
        return true;
    }

    void Close()
    {
        open_ = false;
    }

    bool IsOpen() const
    {
        return open_;
    }

    const std::filesystem::path& MaterialPath() const
    {
        return materialPath_;
    }

    void Draw(ImGuiID)
    {
        ImGui::TextDisabled("HLSL material assets are edited as source files.");
    }

    void SetPreviewTexture(ImTextureID)
    {
    }

    bool CaptureMaterialParameters(Neo::HlslMaterialAsset::MaterialParameters& outParameters) const
    {
        std::string error;
        return open_ && Neo::HlslMaterialAsset::LoadDocument(materialPath_, outParameters, &error);
    }

    bool SaveGraphDocument() const
    {
        return open_;
    }

private:
    std::filesystem::path materialPath_{};
    bool open_ = false;
};
