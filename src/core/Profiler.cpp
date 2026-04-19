#include "neo/core/Profiler.h"

#include <algorithm>

namespace Neo::Core
{
    FrameProfiler::Scope::Scope(FrameProfiler& profiler, std::string_view name)
        : profiler_(&profiler)
        , name_(name)
        , start_(std::chrono::steady_clock::now())
    {
    }

    FrameProfiler::Scope::~Scope()
    {
        if (profiler_ == nullptr)
        {
            return;
        }

        const auto end = std::chrono::steady_clock::now();
        const double milliseconds = std::chrono::duration<double, std::milli>(end - start_).count();
        profiler_->Record(name_, milliseconds);
    }

    void FrameProfiler::BeginFrame()
    {
        samples_.clear();
        totalMilliseconds_ = 0.0;
    }

    void FrameProfiler::EndFrame()
    {
        lastFrameMilliseconds_ = totalMilliseconds_;
        frameHistory_.push_back(lastFrameMilliseconds_);
        if (frameHistory_.size() > kHistorySize)
        {
            frameHistory_.pop_front();
        }
        ++frameIndex_;
    }

    void FrameProfiler::Record(std::string_view name, double milliseconds)
    {
        samples_.push_back(ProfileSample{ std::string(name), milliseconds });
        totalMilliseconds_ += milliseconds;
    }

    const std::vector<ProfileSample>& FrameProfiler::Samples() const noexcept
    {
        return samples_;
    }

    double FrameProfiler::TotalMilliseconds() const noexcept
    {
        return totalMilliseconds_;
    }

    double FrameProfiler::LastFrameMilliseconds() const noexcept
    {
        return lastFrameMilliseconds_;
    }

    FrameProfileSummary FrameProfiler::Summary() const noexcept
    {
        FrameProfileSummary summary{};
        summary.historyFrameCount = frameHistory_.size();
        summary.currentSampleCount = samples_.size();
        summary.lastFrameMilliseconds = lastFrameMilliseconds_;

        if (frameHistory_.empty())
        {
            return summary;
        }

        double total = 0.0;
        double minValue = frameHistory_.front();
        double maxValue = frameHistory_.front();
        for (double frameMilliseconds : frameHistory_)
        {
            total += frameMilliseconds;
            minValue = std::min(minValue, frameMilliseconds);
            maxValue = std::max(maxValue, frameMilliseconds);
        }

        summary.averageFrameMilliseconds = total / static_cast<double>(frameHistory_.size());
        summary.minFrameMilliseconds = minValue;
        summary.maxFrameMilliseconds = maxValue;
        return summary;
    }

    std::uint64_t FrameProfiler::FrameIndex() const noexcept
    {
        return frameIndex_;
    }
}
