#include "neo/EngineApp.h"

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    Neo::EngineApp app;
    return app.Run(instance, showCommand);
}
