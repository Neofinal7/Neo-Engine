#pragma once

#include <chrono>
#include <cstdint>
#include <string_view>
#include <utility>

#include "neo/core/Profiler.h"

namespace Neo::Core
{
    struct FrameInfo
    {
        std::uint64_t frameIndex = 0;
        double deltaSeconds = 0.0;
        double smoothedDeltaSeconds = 0.0;
    };

    struct FrameReport
    {
        FrameInfo frame{};
        FrameProfileSummary profile{};
    };

    class FrameClock
    {
    public:
        FrameClock();

        double Tick();
        double SmoothedDeltaSeconds() const noexcept;
        std::uint64_t FrameIndex() const noexcept;

    private:
        std::chrono::steady_clock::time_point lastTick_;
        double smoothedDeltaSeconds_ = 1.0 / 60.0;
        std::uint64_t frameIndex_ = 0;
    };

    class FramePipeline
    {
    public:
        FramePipeline();

        FrameInfo BeginFrame();
        void EndFrame();
        FrameReport Report() const noexcept;

        template <typename Fn>
        void RunStage(std::string_view name, Fn&& fn)
        {
            FrameProfiler::Scope scope(profiler_, name);
            std::forward<Fn>(fn)();
        }

        FrameProfiler& Profiler() noexcept;
        const FrameProfiler& Profiler() const noexcept;
        const FrameInfo& Info() const noexcept;

    private:
        FrameClock clock_;
        FrameProfiler profiler_;
        FrameInfo info_{};
    };
}
