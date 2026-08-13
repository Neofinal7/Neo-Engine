#pragma once

#include <chrono>
#include <filesystem>
#include <cstdint>
#include <string>
#include <string_view>

namespace Neo::Core
{
    struct SystemInfo
    {
        std::uint32_t hardwareThreads = 1;
        // Zero means the platform could not report a physical-core count.
        std::uint32_t physicalCores = 0;
        bool is64Bit = sizeof(void*) == 8;
        bool isWindows = false;
    };

    class Platform
    {
    public:
        static SystemInfo QuerySystemInfo();
        static void DebugPrint(std::string_view text);
        static std::filesystem::path ExecutablePath();
        static std::filesystem::path ExecutableDirectory();
        static void YieldThread();
        static void SleepFor(std::chrono::milliseconds duration);
        static bool EnableHighDpiAwareness();
        static bool LaunchProcess(const std::filesystem::path& executablePath, std::wstring_view arguments, std::string* outError = nullptr);
    };
}
