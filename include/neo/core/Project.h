#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace Neo::Core
{
    struct ProjectInfo
    {
        std::string name;
        std::filesystem::path rootPath;
        std::filesystem::path projectFilePath;
        std::filesystem::path engineRootPath;
        std::filesystem::path contentPath;
        std::filesystem::path scenesPath;
        std::filesystem::path startupScenePath;
        std::filesystem::path savedPath;
        bool startInPlayMode = false;
        bool physicsTestBalls = false;
    };

    class Project
    {
    public:
        bool Create(const std::filesystem::path& projectRoot, std::string_view name, std::string* errorMessage = nullptr);
        bool Open(const std::filesystem::path& projectPath, std::string* errorMessage = nullptr);
        bool SaveManifest(std::string* errorMessage = nullptr) const;
        bool SyncProjectExecutable(const std::filesystem::path& projectHostTemplatePath, std::string* errorMessage = nullptr) const;

        bool IsValid() const noexcept;
        const ProjectInfo& Info() const noexcept;

        const std::filesystem::path& RootPath() const noexcept;
        const std::filesystem::path& ProjectFilePath() const noexcept;
        const std::filesystem::path& EngineRootPath() const noexcept;
        const std::filesystem::path& ContentPath() const noexcept;
        const std::filesystem::path& ScenesPath() const noexcept;
        const std::filesystem::path& StartupScenePath() const noexcept;
        const std::filesystem::path& SavedPath() const noexcept;

        void SetEngineRootPath(const std::filesystem::path& engineRootPath);
        void SetStartupScenePath(const std::filesystem::path& startupScenePath);
        std::filesystem::path EditorExecutablePath() const;
        std::filesystem::path ProjectExecutablePath() const;
        std::filesystem::path EditorStatePath() const;
        bool StartInPlayMode() const noexcept;
        bool PhysicsTestBalls() const noexcept;

    private:
        static std::string SanitizeProjectName(std::string_view name);
        static bool WriteManifest(const ProjectInfo& info, std::string* errorMessage);
        static bool ReadManifest(const std::filesystem::path& manifestPath, ProjectInfo& info, std::string* errorMessage);
        static void UpdateDerivedPaths(ProjectInfo& info);

        ProjectInfo info_{};
    };
}
