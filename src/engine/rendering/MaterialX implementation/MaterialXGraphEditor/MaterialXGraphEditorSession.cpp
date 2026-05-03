#include <MaterialXGraphEditor/MaterialXGraphEditorSession.h>

#include <MaterialXMaterialAsset.h>
#include <MaterialXGraphEditor/Graph.h>
#include <MaterialXFormat/Environ.h>
#include <imgui_node_editor.h>

struct MaterialXGraphEditorSession::Impl
{
    std::unique_ptr<Graph> graph{};
};

void MaterialXGraphEditorSession::DestroyImpl(Impl* impl)
{
    delete impl;
}

MaterialXGraphEditorSession::~MaterialXGraphEditorSession()
{
    Close();
}

namespace
{
    ax::NodeEditor::EditorContext* CreateNodeEditorContext()
    {
        ax::NodeEditor::Config config;
        config.SettingsFile = nullptr;
        return ax::NodeEditor::CreateEditor(&config);
    }
}

namespace
{
    std::filesystem::path ResolveMaterialXPath(const std::filesystem::path& materialXRoot)
    {
        if (!materialXRoot.empty())
        {
            return materialXRoot;
        }

        return std::filesystem::current_path() / "third_party" / "MaterialX";
    }
}

bool MaterialXGraphEditorSession::Open(const std::filesystem::path& materialPath, const std::filesystem::path& materialXRoot)
{
        if (!impl_)
        {
            impl_.reset(new Impl());
        }

        if (!editorContext_)
        {
            editorContext_ = CreateNodeEditorContext();
        }

        if (materialPath.empty())
        {
            return false;
        }

        const std::filesystem::path absoluteMaterialPath = std::filesystem::absolute(materialPath);
        if (!std::filesystem::exists(absoluteMaterialPath))
        {
            return false;
        }

        materialPath_ = absoluteMaterialPath;
        materialXRoot_ = ResolveMaterialXPath(materialXRoot);

        mx::FileSearchPath searchPath;
        searchPath.append(mx::FilePath(std::filesystem::current_path().generic_string()));
        if (!materialXRoot_.empty())
        {
            searchPath.append(mx::FilePath(materialXRoot_.generic_string()));
        }

        mx::FilePathVec libraryFolders;
        libraryFolders.emplace_back("libraries");

        impl_->graph = std::make_unique<Graph>(
            materialPath_.generic_string(),
            std::string{},
            searchPath,
            libraryFolders,
            1280,
            960,
            256.0f);

        if (impl_->graph)
        {
            impl_->graph->setEmbeddedMode(true);
            open_ = true;
            return true;
        }

        open_ = false;
        return false;
}

void MaterialXGraphEditorSession::Close()
{
        if (impl_)
        {
            impl_->graph.reset();
        }
        if (editorContext_)
        {
            ax::NodeEditor::DestroyEditor(static_cast<ax::NodeEditor::EditorContext*>(editorContext_));
            editorContext_ = nullptr;
        }
        materialPath_.clear();
        materialXRoot_.clear();
        open_ = false;
}

void MaterialXGraphEditorSession::Draw(ImGuiID dockId)
{
        if (!open_ || !impl_ || !impl_->graph)
        {
            return;
        }

        if (dockId != 0)
        {
            ImGui::SetNextWindowDockID(dockId, ImGuiCond_FirstUseEver);
        }

        auto* previousContext = ax::NodeEditor::GetCurrentEditor();
        ax::NodeEditor::SetCurrentEditor(static_cast<ax::NodeEditor::EditorContext*>(editorContext_));
        impl_->graph->drawGraph(ImGui::GetMousePos());
        ax::NodeEditor::SetCurrentEditor(previousContext);
}

void MaterialXGraphEditorSession::SetPreviewTexture(ImTextureID texture)
{
        if (impl_ && impl_->graph)
        {
            impl_->graph->setEmbeddedPreviewTexture(texture);
        }
}

bool MaterialXGraphEditorSession::CaptureMaterialParameters(Neo::MaterialXAsset::MaterialParameters& outParameters) const
{
        if (!impl_ || !impl_->graph)
        {
            return false;
        }

        const mx::DocumentPtr document = impl_->graph->getDocument();
        if (!document)
        {
            return false;
        }

        return Neo::MaterialXAsset::PopulateParametersFromDocument(document, materialPath_, outParameters);
}

bool MaterialXGraphEditorSession::SaveGraphDocument() const
{
        if (!impl_ || !impl_->graph || materialPath_.empty() || !editorContext_)
        {
            return false;
        }

        try
        {
            auto* previousContext = ax::NodeEditor::GetCurrentEditor();
            ax::NodeEditor::SetCurrentEditor(static_cast<ax::NodeEditor::EditorContext*>(editorContext_));
            bool saved = false;
            try
            {
                saved = impl_->graph->saveGraphDocument();
            }
            catch (...)
            {
                ax::NodeEditor::SetCurrentEditor(previousContext);
                return false;
            }
            ax::NodeEditor::SetCurrentEditor(previousContext);
            return saved;
        }
        catch (...)
        {
            return false;
        }
}
