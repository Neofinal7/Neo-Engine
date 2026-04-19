#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <latch>
#include <algorithm>
#include <utility>
#include <type_traits>
#include <vector>

namespace Neo::Core
{
    class JobSystem
    {
    public:
        explicit JobSystem(std::uint32_t workerCount = 0);
        ~JobSystem();

        void Start(std::uint32_t workerCount = 0);
        void Shutdown();

        template <typename Fn>
        void Enqueue(Fn&& fn)
        {
            EnqueueJob(std::function<void()>(std::forward<Fn>(fn)));
        }

        template <typename Fn>
        auto EnqueueFuture(Fn&& fn) -> std::future<std::invoke_result_t<Fn>>;

        template <typename Fn>
        void ParallelFor(std::size_t begin, std::size_t end, std::size_t grainSize, Fn&& fn);

        void WaitIdle();

        std::uint32_t WorkerCount() const noexcept;
        std::uint64_t PendingJobs() const noexcept;

    private:
        void EnqueueJob(std::function<void()> job);
        void WorkerLoop();

        std::vector<std::thread> workers_;
        std::deque<std::function<void()>> jobs_;
        mutable std::mutex mutex_;
        std::condition_variable cv_;
        std::condition_variable idleCv_;
        bool stopping_ = false;
        std::uint32_t workerCount_ = 0;
        std::uint64_t pendingJobs_ = 0;
    };

    template <typename Fn>
    auto JobSystem::EnqueueFuture(Fn&& fn) -> std::future<std::invoke_result_t<Fn>>
    {
        using Result = std::invoke_result_t<Fn>;
        auto task = std::make_shared<std::packaged_task<Result()>>(std::forward<Fn>(fn));
        std::future<Result> future = task->get_future();
        Enqueue([task]()
        {
            (*task)();
        });
        return future;
    }

    template <typename Fn>
    void JobSystem::ParallelFor(std::size_t begin, std::size_t end, std::size_t grainSize, Fn&& fn)
    {
        if (begin >= end)
        {
            return;
        }

        grainSize = grainSize == 0 ? 1 : grainSize;
        const std::size_t total = end - begin;
        const std::size_t jobCount = (total + grainSize - 1) / grainSize;
        auto completion = std::make_shared<std::latch>(static_cast<std::ptrdiff_t>(jobCount));
        auto work = std::make_shared<std::decay_t<Fn>>(std::forward<Fn>(fn));

        for (std::size_t jobIndex = 0; jobIndex < jobCount; ++jobIndex)
        {
            const std::size_t jobBegin = begin + jobIndex * grainSize;
            const std::size_t jobEnd = std::min(jobBegin + grainSize, end);
            Enqueue([completion, jobBegin, jobEnd, work]() mutable
            {
                for (std::size_t i = jobBegin; i < jobEnd; ++i)
                {
                    (*work)(i);
                }
                completion->count_down();
            });
        }

        completion->wait();
    }
}
