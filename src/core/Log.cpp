#include "neo/core/Log.h"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <system_error>

namespace Neo::Core::Log
{
    namespace
    {
        struct LoggerState
        {
            std::mutex mutex;
            std::ofstream file;
            std::filesystem::path logFilePath{};
            std::string applicationName{};
            LogLevel minimumLevel = LogLevel::Info;
            bool initialized = false;
            bool writeFile = true;
            bool writeDebugger = true;
            bool writeConsole = true;
        };

        LoggerState& State()
        {
            static LoggerState state;
            return state;
        }

        const wchar_t* EnvironmentVariableName()
        {
            return L"NEO_LOG_LEVEL";
        }

        std::filesystem::path ExecutableDirectory()
        {
            std::wstring buffer(256, L'\0');
            for (;;)
            {
                const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
                if (length == 0)
                {
                    return std::filesystem::current_path();
                }

                if (length < buffer.size() - 1)
                {
                    return std::filesystem::path(std::wstring(buffer.data(), length)).parent_path();
                }

                buffer.resize(buffer.size() * 2, L'\0');
            }
        }

        std::string SanitizeApplicationName(std::string_view applicationName)
        {
            std::string result(applicationName);
            for (char& character : result)
            {
                const unsigned char value = static_cast<unsigned char>(character);
                if (value < 0x20 || character == '<' || character == '>' || character == ':'
                    || character == '"' || character == '/' || character == '\\'
                    || character == '|' || character == '?' || character == '*')
                {
                    character = '_';
                }
            }

            if (result.empty())
            {
                result = "NeoEngine";
            }
            return result;
        }

        std::filesystem::path FallbackLogDirectory()
        {
            wchar_t buffer[32768]{};
            const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, static_cast<DWORD>(std::size(buffer)));
            if (length > 0 && length < std::size(buffer))
            {
                return std::filesystem::path(std::wstring(buffer, length)) / "NeoEngine" / "Logs";
            }

            std::error_code ec;
            const std::filesystem::path temporaryDirectory = std::filesystem::temp_directory_path(ec);
            return (!ec && !temporaryDirectory.empty())
                ? temporaryDirectory / "NeoEngine" / "Logs"
                : std::filesystem::current_path();
        }

        std::filesystem::path ResolveLogDirectory(const LogConfig& config)
        {
            if (!config.directory.empty())
            {
                return config.directory;
            }

            return ExecutableDirectory() / "Logs";
        }

        std::string ReadEnvironmentLevel()
        {
            wchar_t buffer[64]{};
            const DWORD length = GetEnvironmentVariableW(
                EnvironmentVariableName(),
                buffer,
                static_cast<DWORD>(std::size(buffer)));
            if (length == 0 || length >= std::size(buffer))
            {
                return {};
            }

            std::string value;
            value.reserve(length);
            for (DWORD index = 0; index < length; ++index)
            {
                const wchar_t character = buffer[index];
                value.push_back(static_cast<char>(character >= L'A' && character <= L'Z'
                    ? character - L'A' + L'a'
                    : character));
            }
            return value;
        }

        LogLevel ParseLevel(std::string value, LogLevel fallback)
        {
            std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });

            if (value == "trace") return LogLevel::Trace;
            if (value == "debug") return LogLevel::Debug;
            if (value == "info") return LogLevel::Info;
            if (value == "warning" || value == "warn") return LogLevel::Warning;
            if (value == "error") return LogLevel::Error;
            if (value == "critical" || value == "fatal") return LogLevel::Critical;
            if (value == "off" || value == "none") return LogLevel::Off;
            return fallback;
        }

        std::filesystem::path MakeLogFilePath(const std::filesystem::path& directory, std::string_view applicationName)
        {
            SYSTEMTIME time{};
            GetLocalTime(&time);

            char fileName[256]{};
            std::snprintf(
                fileName,
                sizeof(fileName),
                "%s_%04u%02u%02u_%02u%02u%02u_%lu.log",
                applicationName.data(),
                static_cast<unsigned>(time.wYear),
                static_cast<unsigned>(time.wMonth),
                static_cast<unsigned>(time.wDay),
                static_cast<unsigned>(time.wHour),
                static_cast<unsigned>(time.wMinute),
                static_cast<unsigned>(time.wSecond),
                static_cast<unsigned long>(GetCurrentProcessId()));
            return directory / fileName;
        }

        const char* FileNameOnly(const char* path)
        {
            if (path == nullptr)
            {
                return "";
            }

            const char* slash = std::strrchr(path, '/');
            const char* backslash = std::strrchr(path, '\\');
            const char* separator = slash > backslash ? slash : backslash;
            return separator != nullptr ? separator + 1 : path;
        }

        std::string FormatLine(
            LogLevel level,
            std::string_view category,
            std::string_view message,
            std::source_location location)
        {
            SYSTEMTIME time{};
            GetLocalTime(&time);

            char prefix[512]{};
            const char* fileName = FileNameOnly(location.file_name());
            std::snprintf(
                prefix,
                sizeof(prefix),
                "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%s] [T:%lu] [%.*s] [%s:%u] ",
                static_cast<unsigned>(time.wYear),
                static_cast<unsigned>(time.wMonth),
                static_cast<unsigned>(time.wDay),
                static_cast<unsigned>(time.wHour),
                static_cast<unsigned>(time.wMinute),
                static_cast<unsigned>(time.wSecond),
                static_cast<unsigned>(time.wMilliseconds),
                LevelName(level).data(),
                static_cast<unsigned long>(GetCurrentThreadId()),
                static_cast<int>(std::min<std::size_t>(category.size(), 120)),
                category.data(),
                fileName,
                static_cast<unsigned>(location.line()));

            std::string line(prefix);
            line.append(message.data(), message.size());
            if (line.empty() || line.back() != '\n')
            {
                line.push_back('\n');
            }
            return line;
        }

        void EnsureInitialized() noexcept
        {
            if (IsInitialized())
            {
                return;
            }

            try
            {
                Initialize("NeoEngine");
            }
            catch (...)
            {
                // Logging must never become the reason the engine fails to start.
            }
        }
    }

    void Initialize(std::string_view applicationName, const LogConfig& config) noexcept
    {
        LoggerState& state = State();
        try
        {
            std::filesystem::path logFilePath;
            std::string safeApplicationName;

            {
                std::lock_guard<std::mutex> lock(state.mutex);
                if (state.initialized)
                {
                    return;
                }

                safeApplicationName = SanitizeApplicationName(applicationName);
                const std::filesystem::path requestedDirectory = ResolveLogDirectory(config);
                std::error_code ec;
                std::filesystem::create_directories(requestedDirectory, ec);
                std::filesystem::path logDirectory = requestedDirectory;
                if (ec)
                {
                    logDirectory = FallbackLogDirectory();
                    ec.clear();
                    std::filesystem::create_directories(logDirectory, ec);
                }

                state.applicationName = safeApplicationName;
                state.minimumLevel = ParseLevel(ReadEnvironmentLevel(), config.minimumLevel);
                state.writeFile = config.writeFile;
                state.writeDebugger = config.writeDebugger;
                state.writeConsole = config.writeConsole;

                if (state.writeFile && !ec)
                {
                    logFilePath = MakeLogFilePath(logDirectory, safeApplicationName);
                    state.file.open(logFilePath, std::ios::out | std::ios::trunc | std::ios::binary);
                    if (!state.file)
                    {
                        const std::filesystem::path fallbackDirectory = FallbackLogDirectory();
                        std::error_code fallbackEc;
                        std::filesystem::create_directories(fallbackDirectory, fallbackEc);
                        if (!fallbackEc)
                        {
                            logFilePath = MakeLogFilePath(fallbackDirectory, safeApplicationName);
                            state.file.open(logFilePath, std::ios::out | std::ios::trunc | std::ios::binary);
                        }
                    }
                }

                state.logFilePath = logFilePath;
                state.initialized = true;
            }

            const std::filesystem::path path = LogFilePath();
            std::string startupMessage = "Logger initialized. Minimum level=";
            startupMessage += LevelName(MinimumLevel());
            if (!path.empty())
            {
                startupMessage += ". File=";
                startupMessage += path.generic_string();
            }
            Write(LogLevel::Info, "Logging", startupMessage, std::source_location::current());
        }
        catch (...)
        {
            // A diagnostics failure must never prevent the engine from starting.
            // Mark the logger initialized so future log calls do not repeatedly
            // retry a failing filesystem operation; the debugger sink remains
            // available through the default state.
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                state.initialized = true;
            }
            Write(LogLevel::Critical, "Logging", "Logger initialization failed; continuing with best-effort diagnostics.");
        }
    }

    void Shutdown() noexcept
    {
        LoggerState& state = State();
        std::lock_guard<std::mutex> lock(state.mutex);
        if (state.file.is_open())
        {
            state.file.flush();
            state.file.close();
        }
        state.logFilePath.clear();
        state.applicationName.clear();
        state.minimumLevel = LogLevel::Info;
        state.writeFile = true;
        state.writeDebugger = true;
        state.writeConsole = true;
        state.initialized = false;
    }

    bool IsInitialized() noexcept
    {
        LoggerState& state = State();
        std::lock_guard<std::mutex> lock(state.mutex);
        return state.initialized;
    }

    void SetMinimumLevel(LogLevel level) noexcept
    {
        LoggerState& state = State();
        std::lock_guard<std::mutex> lock(state.mutex);
        state.minimumLevel = level;
    }

    LogLevel MinimumLevel() noexcept
    {
        LoggerState& state = State();
        std::lock_guard<std::mutex> lock(state.mutex);
        return state.minimumLevel;
    }

    bool ShouldLog(LogLevel level) noexcept
    {
        EnsureInitialized();
        LoggerState& state = State();
        std::lock_guard<std::mutex> lock(state.mutex);
        return level != LogLevel::Off
            && state.minimumLevel != LogLevel::Off
            && static_cast<std::uint8_t>(level) >= static_cast<std::uint8_t>(state.minimumLevel);
    }

    std::filesystem::path LogFilePath()
    {
        LoggerState& state = State();
        std::lock_guard<std::mutex> lock(state.mutex);
        return state.logFilePath;
    }

    std::string_view LevelName(LogLevel level) noexcept
    {
        switch (level)
        {
        case LogLevel::Trace: return "TRACE";
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info: return "INFO";
        case LogLevel::Warning: return "WARN";
        case LogLevel::Error: return "ERROR";
        case LogLevel::Critical: return "CRITICAL";
        case LogLevel::Off: return "OFF";
        default: return "UNKNOWN";
        }
    }

    void Write(
        LogLevel level,
        std::string_view category,
        std::string_view message,
        std::source_location location) noexcept
    {
        if (level == LogLevel::Off)
        {
            return;
        }

        try
        {
            EnsureInitialized();

            LoggerState& state = State();
            std::lock_guard<std::mutex> lock(state.mutex);
            if (state.minimumLevel == LogLevel::Off
                || static_cast<std::uint8_t>(level) < static_cast<std::uint8_t>(state.minimumLevel))
            {
                return;
            }

            const std::string line = FormatLine(level, category, message, location);
            if (state.file.is_open())
            {
                state.file.write(line.data(), static_cast<std::streamsize>(line.size()));
                state.file.flush();
            }

            if (state.writeDebugger)
            {
                OutputDebugStringA(line.c_str());
            }

            if (state.writeConsole)
            {
                const HANDLE standardError = GetStdHandle(STD_ERROR_HANDLE);
                DWORD consoleMode = 0;
                if (standardError != nullptr && standardError != INVALID_HANDLE_VALUE
                    && GetConsoleMode(standardError, &consoleMode))
                {
                    DWORD written = 0;
                    WriteConsoleA(standardError, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
                }
            }
        }
        catch (...)
        {
            // Diagnostics must remain best-effort and must not mask the real error.
        }
    }

    void WriteFormat(
        LogLevel level,
        std::string_view category,
        std::source_location location,
        const char* format,
        ...) noexcept
    {
        if (!ShouldLog(level))
        {
            return;
        }

        if (format == nullptr)
        {
            Write(level, category, "<null log format>", location);
            return;
        }

        try
        {
            char stackBuffer[1024]{};
            va_list arguments;
            va_start(arguments, format);
            const int requiredLength = std::vsnprintf(stackBuffer, sizeof(stackBuffer), format, arguments);
            va_end(arguments);

            if (requiredLength < 0)
            {
                Write(level, category, "<log formatting failed>", location);
                return;
            }

            if (static_cast<std::size_t>(requiredLength) < sizeof(stackBuffer))
            {
                Write(level, category, std::string_view(stackBuffer, static_cast<std::size_t>(requiredLength)), location);
                return;
            }

            std::string message(static_cast<std::size_t>(requiredLength) + 1, '\0');
            va_start(arguments, format);
            std::vsnprintf(message.data(), message.size(), format, arguments);
            va_end(arguments);
            message.resize(static_cast<std::size_t>(requiredLength));
            Write(level, category, message, location);
        }
        catch (...)
        {
            Write(level, category, "<log formatting failed>", location);
        }
    }
}
