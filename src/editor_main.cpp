#include "neo/EngineApp.h"

#include <SDL3/SDL_main.h>
#include <string>
#include <string_view>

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


    std::filesystem::path ParseStartupProjectPath(int argumentCount, char** argumentValues)
    {
        std::filesystem::path startupProjectPath;
        for (int index = 1; index < argumentCount; ++index)
        {
            const std::string_view argument(argumentValues[index] != nullptr ? argumentValues[index] : "");
            if (argument == "--project" && index + 1 < argumentCount)
            {
                startupProjectPath = PathFromUtf8(argumentValues[index + 1]);
                ++index;
                continue;
            }

            if (!argument.empty() && argument.front() != '-' && startupProjectPath.empty())
            {
                startupProjectPath = PathFromUtf8(argument);
            }
        }

        return startupProjectPath;
    }
}

int main(int argc, char** argv)
{
    Neo::EngineApp app;
    Neo::EngineAppLaunchOptions options{};
    options.hostMode = Neo::EngineAppHostMode::Editor;
    options.startupProjectPath = ParseStartupProjectPath(argc, argv);
    return app.Run(options);
}
