#pragma once

#include <cstdint>
#include <filesystem>
#include <source_location>
#include <string>
#include <string_view>

namespace Neo::Core
{
    enum class LogLevel : std::uint8_t
    {
        Trace = 0,
        Debug,
        Info,
        Warning,
        Error,
        Critical,
        Off
    };

    struct LogConfig
    {
        std::filesystem::path directory{};
        LogLevel minimumLevel = LogLevel::Info;
        bool writeFile = true;
        bool writeDebugger = true;
        bool writeConsole = true;
    };

    namespace Log
    {
        // The logger is deliberately safe to use before explicit initialization.
        // In that case it creates a default log beside the running executable.
        void Initialize(std::string_view applicationName, const LogConfig& config = {}) noexcept;
        void Shutdown() noexcept;

        bool IsInitialized() noexcept;
        void SetMinimumLevel(LogLevel level) noexcept;
        LogLevel MinimumLevel() noexcept;
        bool ShouldLog(LogLevel level) noexcept;

        std::filesystem::path LogFilePath();
        std::string_view LevelName(LogLevel level) noexcept;

        void Write(
            LogLevel level,
            std::string_view category,
            std::string_view message,
            std::source_location location = std::source_location::current()) noexcept;

        void WriteFormat(
            LogLevel level,
            std::string_view category,
            std::source_location location,
            const char* format,
            ...) noexcept;
    }
}

#define NEO_LOG_TRACE(category, message) \
    ::Neo::Core::Log::Write(::Neo::Core::LogLevel::Trace, (category), (message), std::source_location::current())
#define NEO_LOG_DEBUG(category, message) \
    ::Neo::Core::Log::Write(::Neo::Core::LogLevel::Debug, (category), (message), std::source_location::current())
#define NEO_LOG_INFO(category, message) \
    ::Neo::Core::Log::Write(::Neo::Core::LogLevel::Info, (category), (message), std::source_location::current())
#define NEO_LOG_WARNING(category, message) \
    ::Neo::Core::Log::Write(::Neo::Core::LogLevel::Warning, (category), (message), std::source_location::current())
#define NEO_LOG_ERROR(category, message) \
    ::Neo::Core::Log::Write(::Neo::Core::LogLevel::Error, (category), (message), std::source_location::current())
#define NEO_LOG_CRITICAL(category, message) \
    ::Neo::Core::Log::Write(::Neo::Core::LogLevel::Critical, (category), (message), std::source_location::current())

#define NEO_LOG_TRACEF(category, format, ...) \
    ::Neo::Core::Log::WriteFormat(::Neo::Core::LogLevel::Trace, (category), std::source_location::current(), (format) __VA_OPT__(, ) __VA_ARGS__)
#define NEO_LOG_DEBUGF(category, format, ...) \
    ::Neo::Core::Log::WriteFormat(::Neo::Core::LogLevel::Debug, (category), std::source_location::current(), (format) __VA_OPT__(, ) __VA_ARGS__)
#define NEO_LOG_INFOF(category, format, ...) \
    ::Neo::Core::Log::WriteFormat(::Neo::Core::LogLevel::Info, (category), std::source_location::current(), (format) __VA_OPT__(, ) __VA_ARGS__)
#define NEO_LOG_WARNINGF(category, format, ...) \
    ::Neo::Core::Log::WriteFormat(::Neo::Core::LogLevel::Warning, (category), std::source_location::current(), (format) __VA_OPT__(, ) __VA_ARGS__)
#define NEO_LOG_ERRORF(category, format, ...) \
    ::Neo::Core::Log::WriteFormat(::Neo::Core::LogLevel::Error, (category), std::source_location::current(), (format) __VA_OPT__(, ) __VA_ARGS__)
#define NEO_LOG_CRITICALF(category, format, ...) \
    ::Neo::Core::Log::WriteFormat(::Neo::Core::LogLevel::Critical, (category), std::source_location::current(), (format) __VA_OPT__(, ) __VA_ARGS__)
