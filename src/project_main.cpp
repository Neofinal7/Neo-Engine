#include "neo/core/Platform.h"
#include "neo/core/Project.h"

#include <array>
#include <string_view>

#include <Windows.h>
#include <shellapi.h>

namespace
{
    std::filesystem::path ParseProjectPathFromCommandLine()
    {
        int argumentCount = 0;
        LPWSTR* argumentValues = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
        if (argumentValues == nullptr)
        {
            return {};
        }

        std::filesystem::path projectPath;
        for (int index = 1; index < argumentCount; ++index)
        {
            const std::wstring_view argument(argumentValues[index]);
            if (argument == L"--project" && index + 1 < argumentCount)
            {
                projectPath = std::filesystem::path(argumentValues[index + 1]);
                ++index;
                continue;
            }

            if (!argument.empty() && argument.front() != L'-' && projectPath.empty())
            {
                projectPath = std::filesystem::path(argumentValues[index]);
            }
        }

        LocalFree(argumentValues);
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
            if (std::filesystem::exists(preferredPath, ec) && !ec)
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

            if (!entry.is_regular_file())
            {
                continue;
            }

            const std::filesystem::path extension = entry.path().extension();
            if (extension == ".project" || extension == ".neo-project")
            {
                return entry.path();
            }
        }

        return {};
    }

    int Fail(const std::string& message, const char* title)
    {
        MessageBoxA(nullptr, message.c_str(), title, MB_OK | MB_ICONERROR);
        return -1;
    }
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    std::filesystem::path projectPath = ParseProjectPathFromCommandLine();
    if (projectPath.empty())
    {
        projectPath = FindAdjacentProjectFile();
    }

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

    const std::wstring arguments = L"--project \"" + project.ProjectFilePath().wstring() + L"\"";
    if (!Neo::Core::Platform::LaunchProcess(project.EditorExecutablePath(), arguments, &errorMessage))
    {
        return Fail(errorMessage, "Neo Project");
    }

    return 0;
}
