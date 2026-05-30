#include "neo/EngineApp.h"

#include <Windows.h>
#include <shellapi.h>
#include <string_view>

namespace
{
    std::filesystem::path ParseStartupProjectPath()
    {
        int argumentCount = 0;
        LPWSTR* argumentValues = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
        if (argumentValues == nullptr)
        {
            return {};
        }

        std::filesystem::path startupProjectPath;
        for (int index = 1; index < argumentCount; ++index)
        {
            const std::wstring_view argument(argumentValues[index]);
            if (argument == L"--project" && index + 1 < argumentCount)
            {
                startupProjectPath = std::filesystem::path(argumentValues[index + 1]);
                ++index;
                continue;
            }

            if (!argument.empty() && argument.front() != L'-' && startupProjectPath.empty())
            {
                startupProjectPath = std::filesystem::path(argumentValues[index]);
            }
        }

        LocalFree(argumentValues);
        return startupProjectPath;
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    Neo::EngineApp app;
    Neo::EngineAppLaunchOptions options{};
    options.hostMode = Neo::EngineAppHostMode::Editor;
    options.startupProjectPath = ParseStartupProjectPath();
    return app.Run(instance, showCommand, options);
}
