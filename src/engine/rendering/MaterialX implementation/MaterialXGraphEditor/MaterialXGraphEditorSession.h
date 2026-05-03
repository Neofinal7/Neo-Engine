#pragma once

#include <MaterialXMaterialAsset.h>
#include <filesystem>
#include <memory>
#include <imgui.h>

class MaterialXGraphEditorSession
{
public:
    MaterialXGraphEditorSession() = default;
    ~MaterialXGraphEditorSession();

    bool Open(const std::filesystem::path& materialPath, const std::filesystem::path& materialXRoot);
    void Close();
    void Draw(ImGuiID dockId);
    void SetPreviewTexture(ImTextureID texture);
    bool CaptureMaterialParameters(Neo::MaterialXAsset::MaterialParameters& outParameters) const;
    bool SaveGraphDocument() const;

    bool IsOpen() const
    {
        return open_;
    }

    const std::filesystem::path& MaterialPath() const
    {
        return materialPath_;
    }

private:
    struct Impl;
    using ImplDeleter = void (*)(Impl*);
    static void DestroyImpl(Impl* impl);
    std::unique_ptr<Impl, ImplDeleter> impl_{ nullptr, &MaterialXGraphEditorSession::DestroyImpl };
    struct EditorContextDeleter;
    void* editorContext_ = nullptr;
    std::filesystem::path materialPath_{};
    std::filesystem::path materialXRoot_{};
    bool open_ = false;
};
