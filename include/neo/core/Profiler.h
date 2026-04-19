#pragma once

#include <cstddef>
#include <chrono>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace Neo::Core
{
    struct ProfileSample
    {
        std::string name;
        double milliseconds = 0.0;
    };

    struct FrameProfileSummary
    {
        std::size_t historyFrameCount = 0;
        std::size_t currentSampleCount = 0;
        double lastFrameMilliseconds = 0.0;
        double averageFrameMilliseconds = 0.0;
        double minFrameMilliseconds = 0.0;
        double maxFrameMilliseconds = 0.0;
    };

    class FrameProfiler
    {
    public:
        class Scope
        {
        public:
            Scope(FrameProfiler& profiler, std::string_view name);
            ~Scope();

            Scope(const Scope&) = delete;
            Scope& operator=(const Scope&) = delete;

        private:
            FrameProfiler* profiler_ = nullptr;
            std::string_view name_;
            std::chrono::steady_clock::time_point start_;
        };

        void BeginFrame();
        void EndFrame();

        void Record(std::string_view name, double milliseconds);
        const std::vector<ProfileSample>& Samples() const noexcept;
        double TotalMilliseconds() const noexcept;
        double LastFrameMilliseconds() const noexcept;
        FrameProfileSummary Summary() const noexcept;
        std::uint64_t FrameIndex() const noexcept;

    private:
        std::vector<ProfileSample> samples_;
        std::deque<double> frameHistory_;
        double totalMilliseconds_ = 0.0;
        double lastFrameMilliseconds_ = 0.0;
        std::uint64_t frameIndex_ = 0;
        static constexpr std::size_t kHistorySize = 240;
    };
}
