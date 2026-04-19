#include "neo/core/Platform.h"

#include <thread>
#include <string>

#include <Windows.h>

namespace Neo::Core
{
    SystemInfo Platform::QuerySystemInfo()
    {
        SYSTEM_INFO info{};
        GetNativeSystemInfo(&info);

        SystemInfo systemInfo{};
        systemInfo.hardwareThreads = info.dwNumberOfProcessors > 0 ? info.dwNumberOfProcessors : 1;
        systemInfo.is64Bit = sizeof(void*) == 8;
        systemInfo.isWindows = true;
        return systemInfo;
    }

    void Platform::DebugPrint(std::string_view text)
    {
        std::string message{text};
        OutputDebugStringA(message.c_str());
    }

    void Platform::YieldThread()
    {
        SwitchToThread();
    }

    void Platform::SleepFor(std::chrono::milliseconds duration)
    {
        ::Sleep(static_cast<DWORD>(duration.count()));
    }

    bool Platform::EnableHighDpiAwareness()
    {
        if (SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        {
            return true;
        }

        return SetProcessDPIAware() != 0;
    }
}
