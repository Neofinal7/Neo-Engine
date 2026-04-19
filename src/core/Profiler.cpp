#include "neo/core/Profiler.h"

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

    std::uint64_t FrameProfiler::FrameIndex() const noexcept
    {
        return frameIndex_;
    }
}
