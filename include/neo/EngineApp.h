#pragma once

#include <filesystem>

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
        bool startInPlayMode = false;
        bool physicsTestBalls = false;
    };

    class EngineApp
    {
    public:
        int Run(const EngineAppLaunchOptions& options = {});
    };
}
