#include "neo/EngineApp.h"

#include <SDL3/SDL_main.h>

int main(int, char**)
{
    Neo::EngineApp app;
    Neo::EngineAppLaunchOptions options{};
    options.hostMode = Neo::EngineAppHostMode::Launcher;
    return app.Run(options);
}
