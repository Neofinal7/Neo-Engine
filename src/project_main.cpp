#include "neo/core/Platform.h"
#include "neo/core/Project.h"
#include "neo/core/Log.h"

#include <array>
#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

namespace
{
    std::filesystem::path PathFromUtf8(std::string_view text)
    {
        std::u8string encoded;
        encoded.reserve(text.size());
        for (const char character : text)
        {
            encoded.push_back(static_cast<char8_t>(character));
        }
        return std::filesystem::path(encoded);
    }


    bool IsProjectManifestPath(const std::filesystem::path& path)
    {
        std::string extension = path.extension().generic_string();
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char ch)
        {
            return static_cast<char>(std::tolower(ch));
        });
        return extension == ".project" || extension == ".neo-project";
    }

    std::filesystem::path ParseProjectPathFromCommandLine(int argumentCount, char** argumentValues)
    {
        std::filesystem::path projectPath;
        for (int index = 1; index < argumentCount; ++index)
        {
            const std::string_view argument(argumentValues[index] != nullptr ? argumentValues[index] : "");
            if (argument == "--project" && index + 1 < argumentCount)
            {
                projectPath = PathFromUtf8(argumentValues[index + 1]);
                ++index;
                continue;
            }

            if (!argument.empty() && argument.front() != '-' && projectPath.empty())
            {
                projectPath = PathFromUtf8(argument);
            }
        }

        return projectPath;
    }

    std::filesystem::path FindAdjacentProjectFile()
    {
        const std::filesystem::path executablePath = Neo::Core::Platform::ExecutablePath();
        const std::filesystem::path executableDirectory = executablePath.parent_path();
        const std::wstring executableStem = executablePath.stem().wstring();

        const std::array<std::filesystem::path, 2> preferredPaths =
        {
            executableDirectory / (executableStem + L".project"),
            executableDirectory / (executableStem + L".neo-project")
        };

        std::error_code ec;
        for (const std::filesystem::path& preferredPath : preferredPaths)
        {
            ec.clear();
            if (std::filesystem::is_regular_file(preferredPath, ec) && !ec)
            {
                return preferredPath;
            }
        }

        for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(executableDirectory, ec))
        {
            if (ec)
            {
                break;
            }

            std::error_code entryEc;
            if (!entry.is_regular_file(entryEc) || entryEc)
            {
                continue;
            }

            if (IsProjectManifestPath(entry.path()))
            {
                return entry.path();
            }
        }

        return {};
    }

    int Fail(const std::string& message, const char* title)
    {
        NEO_LOG_ERRORF("ProjectHost", "%s: %s", title != nullptr ? title : "Project host failure", message.c_str());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, message.c_str(), nullptr);
        return -1;
    }
}

int main(int argc, char** argv)
{
    Neo::Core::LogConfig logConfig{};
    logConfig.directory = Neo::Core::Platform::ExecutableDirectory() / "Logs";
    Neo::Core::Log::Initialize("NeoProjectHost", logConfig);
    struct LogShutdown
    {
        ~LogShutdown()
        {
            Neo::Core::Log::Shutdown();
        }
    } logShutdown;

    std::filesystem::path projectPath = ParseProjectPathFromCommandLine(argc, argv);
    if (projectPath.empty())
    {
        projectPath = FindAdjacentProjectFile();
    }

    NEO_LOG_INFOF(
        "ProjectHost",
        "Starting project host. ProjectPath=%s",
        projectPath.empty() ? "<none>" : projectPath.generic_string().c_str());

    if (projectPath.empty())
    {
        return Fail("No .project file was found next to this executable.", "Neo Project");
    }

    Neo::Core::Project project;
    std::string errorMessage;
    if (!project.Open(projectPath, &errorMessage))
    {
        return Fail(errorMessage, "Neo Project");
    }

    if (project.EngineRootPath().empty())
    {
        return Fail("This project does not know which Neo Engine installation to use. Open it once from NeoLauncher.exe to repair it.", "Neo Project");
    }

    std::wstring arguments = L"--project \"" + project.ProjectFilePath().wstring() + L"\"";
    if (project.StartInPlayMode())
    {
        arguments += L" --play";
    }
    if (project.PhysicsTestBalls())
    {
        arguments += L" --physics-test-balls";
    }
    NEO_LOG_INFOF(
        "ProjectHost",
        "Launching editor executable=%s",
        project.EditorExecutablePath().generic_string().c_str());
    if (!Neo::Core::Platform::LaunchProcess(project.EditorExecutablePath(), arguments, &errorMessage))
    {
        return Fail(errorMessage, "Neo Project");
    }

    return 0;
}
