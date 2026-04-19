#include "neo/core/FramePipeline.h"

namespace Neo::Core
{
    FrameClock::FrameClock()
        : lastTick_(std::chrono::steady_clock::now())
    {
    }

    double FrameClock::Tick()
    {
        const auto now = std::chrono::steady_clock::now();
        const double deltaSeconds = std::chrono::duration<double>(now - lastTick_).count();
        lastTick_ = now;

        if (deltaSeconds > 0.0)
        {
            constexpr double kSmoothing = 0.10;
            smoothedDeltaSeconds_ = smoothedDeltaSeconds_ * (1.0 - kSmoothing) + deltaSeconds * kSmoothing;
        }

        ++frameIndex_;
        return deltaSeconds;
    }

    double FrameClock::SmoothedDeltaSeconds() const noexcept
    {
        return smoothedDeltaSeconds_;
    }

    std::uint64_t FrameClock::FrameIndex() const noexcept
    {
        return frameIndex_;
    }

    FramePipeline::FramePipeline()
    {
    }

    FrameInfo FramePipeline::BeginFrame()
    {
        const double deltaSeconds = clock_.Tick();
        info_.frameIndex = clock_.FrameIndex();
        info_.deltaSeconds = deltaSeconds;
        info_.smoothedDeltaSeconds = clock_.SmoothedDeltaSeconds();
        profiler_.BeginFrame();
        return info_;
    }

    void FramePipeline::EndFrame()
    {
        profiler_.EndFrame();
    }

    FrameReport FramePipeline::Report() const noexcept
    {
        FrameReport report{};
        report.frame = info_;
        report.profile = profiler_.Summary();
        return report;
    }

    FrameProfiler& FramePipeline::Profiler() noexcept
    {
        return profiler_;
    }

    const FrameProfiler& FramePipeline::Profiler() const noexcept
    {
        return profiler_;
    }

    const FrameInfo& FramePipeline::Info() const noexcept
    {
        return info_;
    }
}
