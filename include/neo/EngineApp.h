#pragma once

#include <filesystem>

#include <Windows.h>

namespace Neo
{
    enum class EngineAppHostMode
    {
        Editor,
        Launcher
    };

    struct EngineAppLaunchOptions
    {
        EngineAppHostMode hostMode = EngineAppHostMode::Editor;
        std::filesystem::path startupProjectPath{};
    };

    class EngineApp
    {
    public:
        int Run(HINSTANCE instance, int showCommand, const EngineAppLaunchOptions& options = {});
    };
}
