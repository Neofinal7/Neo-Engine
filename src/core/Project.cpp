#include "neo/core/Project.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <sstream>
#include <system_error>
#include <utility>

namespace Neo::Core
{
    namespace
    {
        std::filesystem::path MakeDefaultManifestPath(const std::filesystem::path& rootPath, const std::string& projectName)
        {
            if (projectName.empty())
            {
                return rootPath / "NeoEngine.neo-project";
            }

            return rootPath / (projectName + ".neo-project");
        }

        std::map<std::string, std::string> ReadKeyValueFile(const std::filesystem::path& filePath)
        {
            std::ifstream file(filePath);
            std::map<std::string, std::string> values;
            if (!file)
            {
                return values;
            }

            std::string line;
            while (std::getline(file, line))
            {
                const std::size_t equals = line.find('=');
                if (equals == std::string::npos)
                {
                    continue;
                }

                std::string key = line.substr(0, equals);
                std::string value = line.substr(equals + 1);
                values.emplace(std::move(key), std::move(value));
            }

            return values;
        }

        bool WriteTextFile(const std::filesystem::path& filePath, const std::string& text, std::string* errorMessage)
        {
            std::ofstream file(filePath, std::ios::trunc);
            if (!file)
            {
                if (errorMessage != nullptr)
                {
                    *errorMessage = "Failed to open file for writing: " + filePath.generic_string();
                }
                return false;
            }

            file << text;
            if (!file)
            {
                if (errorMessage != nullptr)
                {
                    *errorMessage = "Failed to write file: " + filePath.generic_string();
                }
                return false;
            }

            return true;
        }
    }

    std::string Project::SanitizeProjectName(std::string_view name)
    {
        std::string result(name);
        for (char& ch : result)
        {
            switch (ch)
            {
            case '<':
            case '>':
            case ':':
            case '"':
            case '/':
            case '\\':
            case '|':
            case '?':
            case '*':
                ch = '_';
                break;
            default:
                break;
            }
        }

        result.erase(std::remove_if(result.begin(), result.end(), [](unsigned char ch)
        {
            return std::isspace(static_cast<unsigned char>(ch)) != 0 && ch != ' ';
        }), result.end());

        return result;
    }

    void Project::UpdateDerivedPaths(ProjectInfo& info)
    {
        info.contentPath = info.rootPath / "Content";
        info.scenesPath = info.rootPath / "Scenes";
        info.savedPath = info.rootPath / "Saved";
        if (info.projectFilePath.empty())
        {
            info.projectFilePath = MakeDefaultManifestPath(info.rootPath, info.name);
        }
    }

    bool Project::WriteManifest(const ProjectInfo& info, std::string* errorMessage)
    {
        std::ostringstream stream;
        stream << "version=1\n";
        stream << "name=" << info.name << "\n";
        stream << "root=" << info.rootPath.generic_string() << "\n";
        stream << "content=" << info.contentPath.filename().generic_string() << "\n";
        stream << "scenes=" << info.scenesPath.filename().generic_string() << "\n";
        stream << "saved=" << info.savedPath.filename().generic_string() << "\n";
        return WriteTextFile(info.projectFilePath, stream.str(), errorMessage);
    }

    bool Project::ReadManifest(const std::filesystem::path& manifestPath, ProjectInfo& info, std::string* errorMessage)
    {
        const std::map<std::string, std::string> values = ReadKeyValueFile(manifestPath);
        if (values.empty())
        {
            if (errorMessage != nullptr)
            {
                *errorMessage = "Project manifest is missing or empty: " + manifestPath.generic_string();
            }
            return false;
        }

        info.projectFilePath = manifestPath;
        const auto rootIt = values.find("root");
        info.rootPath = rootIt != values.end() ? std::filesystem::path(rootIt->second) : manifestPath.parent_path();
        const auto nameIt = values.find("name");
        info.name = nameIt != values.end() ? nameIt->second : info.rootPath.filename().generic_string();
        UpdateDerivedPaths(info);
        return true;
    }

    bool Project::Create(const std::filesystem::path& projectRoot, std::string_view name, std::string* errorMessage)
    {
        const std::string sanitizedName = SanitizeProjectName(name);
        if (sanitizedName.empty())
        {
            if (errorMessage != nullptr)
            {
                *errorMessage = "Project name cannot be empty.";
            }
            return false;
        }

        info_ = ProjectInfo{};
        info_.name = sanitizedName;
        if (projectRoot.empty())
        {
            if (errorMessage != nullptr)
            {
                *errorMessage = "Project location cannot be empty.";
            }
            return false;
        }

        std::error_code ec;
        info_.rootPath = std::filesystem::absolute(projectRoot / sanitizedName, ec);
        if (ec)
        {
            ec.clear();
            info_.rootPath = projectRoot / sanitizedName;
        }

        info_.projectFilePath = MakeDefaultManifestPath(info_.rootPath, info_.name);
        UpdateDerivedPaths(info_);

        ec.clear();
        std::filesystem::create_directories(info_.rootPath, ec);
        if (ec)
        {
            if (errorMessage != nullptr)
            {
                *errorMessage = "Failed to create project root: " + info_.rootPath.generic_string();
            }
            return false;
        }

        ec.clear();
        std::filesystem::create_directories(info_.contentPath, ec);
        if (ec)
        {
            if (errorMessage != nullptr)
            {
                *errorMessage = "Failed to create Content folder: " + info_.contentPath.generic_string();
            }
            return false;
        }

        ec.clear();
        std::filesystem::create_directories(info_.scenesPath, ec);
        if (ec)
        {
            if (errorMessage != nullptr)
            {
                *errorMessage = "Failed to create Scenes folder: " + info_.scenesPath.generic_string();
            }
            return false;
        }

        ec.clear();
        std::filesystem::create_directories(info_.savedPath, ec);
        if (ec)
        {
            if (errorMessage != nullptr)
            {
                *errorMessage = "Failed to create Saved folder: " + info_.savedPath.generic_string();
            }
            return false;
        }

        return WriteManifest(info_, errorMessage);
    }

    bool Project::Open(const std::filesystem::path& projectPath, std::string* errorMessage)
    {
        std::filesystem::path manifestPath = projectPath;
        if (std::filesystem::is_directory(projectPath))
        {
            const std::filesystem::path preferredManifest = MakeDefaultManifestPath(projectPath, projectPath.filename().generic_string());
            if (std::filesystem::exists(preferredManifest))
            {
                manifestPath = preferredManifest;
            }
            else
            {
                const std::filesystem::path fallbackManifest = projectPath / "NeoEngine.neo-project";
                if (std::filesystem::exists(fallbackManifest))
                {
                    manifestPath = fallbackManifest;
                }
                else
                {
                    std::error_code ec;
                    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(projectPath, ec))
                    {
                        if (ec)
                        {
                            break;
                        }

                        if (entry.is_regular_file() && entry.path().extension() == ".neo-project")
                        {
                            manifestPath = entry.path();
                            break;
                        }
                    }
                }
            }
        }

        ProjectInfo loadedInfo{};
        if (!ReadManifest(manifestPath, loadedInfo, errorMessage))
        {
            return false;
        }

        info_ = std::move(loadedInfo);
        if (info_.rootPath.empty())
        {
            info_.rootPath = manifestPath.parent_path();
            UpdateDerivedPaths(info_);
        }

        return true;
    }

    bool Project::SaveManifest(std::string* errorMessage) const
    {
        if (!IsValid())
        {
            if (errorMessage != nullptr)
            {
                *errorMessage = "No project is currently loaded.";
            }
            return false;
        }

        return WriteManifest(info_, errorMessage);
    }

    bool Project::IsValid() const noexcept
    {
        return !info_.rootPath.empty() && !info_.name.empty();
    }

    const ProjectInfo& Project::Info() const noexcept
    {
        return info_;
    }

    const std::filesystem::path& Project::RootPath() const noexcept
    {
        return info_.rootPath;
    }

    const std::filesystem::path& Project::ProjectFilePath() const noexcept
    {
        return info_.projectFilePath;
    }

    const std::filesystem::path& Project::ContentPath() const noexcept
    {
        return info_.contentPath;
    }

    const std::filesystem::path& Project::ScenesPath() const noexcept
    {
        return info_.scenesPath;
    }

    const std::filesystem::path& Project::SavedPath() const noexcept
    {
        return info_.savedPath;
    }

    std::filesystem::path Project::EditorStatePath() const
    {
        return info_.savedPath / "EditorState.neo";
    }
}
