#include "neo/EngineApp.h"

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    Neo::EngineApp app;
    Neo::EngineAppLaunchOptions options{};
    options.hostMode = Neo::EngineAppHostMode::Launcher;
    return app.Run(instance, showCommand, options);
}
