#include "neo/core/Platform.h"
#include "neo/core/Log.h"

#include <vector>
#include <thread>
#include <string>
#include <limits>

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
        Log::Write(LogLevel::Debug, "Platform", text);
    }

    std::filesystem::path Platform::ExecutablePath()
    {
        std::vector<wchar_t> buffer(MAX_PATH, L'\0');
        DWORD length = 0;

        while (true)
        {
            length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
            if (length == 0)
            {
                return {};
            }

            if (length < buffer.size() - 1)
            {
                break;
            }

            buffer.resize(buffer.size() * 2, L'\0');
        }

        return std::filesystem::path(std::wstring(buffer.data(), length));
    }

    std::filesystem::path Platform::ExecutableDirectory()
    {
        const std::filesystem::path executablePath = ExecutablePath();
        return executablePath.empty() ? std::filesystem::current_path() : executablePath.parent_path();
    }

    void Platform::YieldThread()
    {
        SwitchToThread();
    }

    void Platform::SleepFor(std::chrono::milliseconds duration)
    {
        if (duration.count() <= 0)
        {
            return;
        }

        constexpr auto maxSleepSlice = std::chrono::milliseconds(
            static_cast<std::chrono::milliseconds::rep>(std::numeric_limits<DWORD>::max()));
        while (duration > maxSleepSlice)
        {
            ::Sleep(std::numeric_limits<DWORD>::max());
            duration -= maxSleepSlice;
        }

        if (duration.count() > 0)
        {
            ::Sleep(static_cast<DWORD>(duration.count()));
        }
    }

    bool Platform::EnableHighDpiAwareness()
    {
        if (SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        {
            Log::Write(LogLevel::Debug, "Platform", "Enabled per-monitor-v2 DPI awareness.");
            return true;
        }

        const bool enabled = SetProcessDPIAware() != 0;
        Log::Write(enabled ? LogLevel::Debug : LogLevel::Warning, "Platform", enabled
            ? "Enabled legacy process DPI awareness."
            : "Failed to enable process DPI awareness.");
        return enabled;
    }

    bool Platform::LaunchProcess(const std::filesystem::path& executablePath, std::wstring_view arguments, std::string* outError)
    {
        if (executablePath.empty())
        {
            Log::Write(LogLevel::Error, "Platform", "LaunchProcess rejected an empty executable path.");
            if (outError != nullptr)
            {
                *outError = "Executable path is empty.";
            }
            return false;
        }

        std::error_code ec;
        if (!std::filesystem::is_regular_file(executablePath, ec) || ec)
        {
            NEO_LOG_ERRORF("Platform", "Executable not found: %s.", executablePath.generic_string().c_str());
            if (outError != nullptr)
            {
                *outError = "Executable not found: " + executablePath.generic_string();
            }
            return false;
        }

        std::wstring commandLine = L"\"";
        commandLine += executablePath.wstring();
        commandLine += L"\"";
        if (!arguments.empty())
        {
            commandLine += L" ";
            commandLine += arguments;
        }
        commandLine.push_back(L'\0');

        STARTUPINFOW startupInfo{};
        startupInfo.cb = sizeof(startupInfo);
        PROCESS_INFORMATION processInfo{};

        std::wstring workingDirectory = executablePath.parent_path().wstring();
        BOOL created = CreateProcessW(
            nullptr,
            commandLine.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW,
            nullptr,
            workingDirectory.empty() ? nullptr : workingDirectory.c_str(),
            &startupInfo,
            &processInfo);

        if (!created)
        {
            if (outError != nullptr)
            {
                const DWORD error = GetLastError();
                NEO_LOG_ERRORF("Platform", "CreateProcessW failed with Win32 error %lu for %s.", static_cast<unsigned long>(error), executablePath.generic_string().c_str());
                *outError = "Failed to launch process (" + std::to_string(error) + "): " + executablePath.generic_string();
            }
            return false;
        }

        CloseHandle(processInfo.hThread);
        CloseHandle(processInfo.hProcess);
        NEO_LOG_INFOF("Platform", "Launched process: %s.", executablePath.generic_string().c_str());
        return true;
    }
}
