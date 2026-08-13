#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <latch>
#include <limits>
#include <algorithm>
#include <utility>
#include <type_traits>
#include <vector>

namespace Neo::Core
{
    class JobSystem
    {
    public:
        static constexpr std::uint32_t kMaxPhysicsConcurrency = 32;

        struct WorkerStatistics
        {
            std::uint64_t executedJobs = 0;
            std::uint64_t stolenJobs = 0;
        };

        struct Statistics
        {
            std::uint32_t workerCount = 0;
            std::uint64_t pendingJobs = 0;
            std::uint64_t totalEnqueuedJobs = 0;
            std::uint64_t totalCompletedJobs = 0;
            std::uint64_t totalStolenJobs = 0;
            std::uint64_t externalJobs = 0;
            std::uint64_t pendingPhysicsJobs = 0;
            std::uint64_t activePhysicsJobs = 0;
            std::uint64_t totalPhysicsJobs = 0;
            std::uint64_t totalCompletedPhysicsJobs = 0;
            std::uint32_t physicsConcurrencyLimit = 1;
            std::vector<WorkerStatistics> workers;
        };

        explicit JobSystem(std::uint32_t workerCount = 0);
        ~JobSystem();

        void Start(std::uint32_t workerCount = 0);
        void Shutdown();

        template <typename Fn>
        bool Enqueue(Fn&& fn)
        {
            return EnqueueJob(std::function<void()>(std::forward<Fn>(fn)), JobLane::Normal);
        }

        template <typename Fn>
        bool EnqueuePhysics(Fn&& fn)
        {
            return EnqueueJob(std::function<void()>(std::forward<Fn>(fn)), JobLane::Physics);
        }

        template <typename Fn>
        auto EnqueueFuture(Fn&& fn) -> std::future<std::invoke_result_t<Fn>>;

        template <typename Fn>
        void ParallelFor(std::size_t begin, std::size_t end, std::size_t grainSize, Fn&& fn);

        void WaitIdle();

        std::uint32_t WorkerCount() const noexcept;
        std::uint32_t PhysicsConcurrencyLimit() const noexcept;
        void SetPhysicsConcurrencyLimit(std::uint32_t maxConcurrentJobs) noexcept;
        std::uint64_t PendingJobs() const noexcept;
        Statistics Stats() const noexcept;
        bool TryExecuteOneJob();

    private:
        enum class JobLane : std::uint8_t
        {
            Normal,
            Physics
        };

        static std::uint32_t CalculateDefaultPhysicsConcurrency(
            std::uint32_t workerCount,
            std::uint32_t physicalCoreCount) noexcept;
        bool EnqueueJob(std::function<void()> job, JobLane lane);
        bool TryTakePhysicsJob(std::function<void()>& job);
        bool HasRunnableJob() const noexcept;
        void WorkerLoop(std::uint32_t workerIndex);

        struct WorkerQueue;
        std::vector<std::thread> workers_;
        std::vector<std::unique_ptr<WorkerQueue>> workerQueues_;
        std::unique_ptr<std::atomic<std::uint64_t>[]> workerExecutedJobs_;
        std::unique_ptr<std::atomic<std::uint64_t>[]> workerStolenJobs_;
        std::deque<std::function<void()>> globalJobs_;
        std::deque<std::function<void()>> physicsJobs_;
        mutable std::mutex globalMutex_;
        mutable std::mutex physicsMutex_;
        mutable std::mutex wakeMutex_;
        std::condition_variable cv_;
        std::atomic<bool> stopping_ = false;
        std::uint32_t workerCount_ = 0;
        std::atomic<std::uint64_t> pendingJobs_ = 0;
        std::atomic<std::uint64_t> pendingNormalJobs_ = 0;
        std::atomic<std::uint64_t> pendingPhysicsJobs_ = 0;
        std::atomic<std::uint64_t> activePhysicsJobs_ = 0;
        std::atomic<std::uint32_t> physicsConcurrencyLimit_ = 1;
        std::atomic<std::uint64_t> totalEnqueuedJobs_ = 0;
        std::atomic<std::uint64_t> totalCompletedJobs_ = 0;
        std::atomic<std::uint64_t> totalPhysicsJobs_ = 0;
        std::atomic<std::uint64_t> totalCompletedPhysicsJobs_ = 0;
        std::atomic<std::uint64_t> totalStolenJobs_ = 0;
        std::atomic<std::uint64_t> externalJobs_ = 0;
        std::atomic<std::uint32_t> externalJobRoundRobin_ = 0;
    };

    template <typename Fn>
    auto JobSystem::EnqueueFuture(Fn&& fn) -> std::future<std::invoke_result_t<Fn>>
    {
        using Result = std::invoke_result_t<Fn>;
        using Callable = std::decay_t<Fn>;

        auto callable = std::make_shared<Callable>(std::forward<Fn>(fn));
        auto promise = std::make_shared<std::promise<Result>>();
        std::future<Result> future = promise->get_future();

        const bool queued = EnqueueJob([callable, promise]() mutable
        {
            try
            {
                if constexpr (std::is_void_v<Result>)
                {
                    std::invoke(*callable);
                    promise->set_value();
                }
                else
                {
                    promise->set_value(std::invoke(*callable));
                }
            }
            catch (...)
            {
                promise->set_exception(std::current_exception());
            }
        }, JobLane::Normal);

        if (!queued)
        {
            promise->set_exception(std::make_exception_ptr(
                std::runtime_error("JobSystem is not running")));
        }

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
        const std::size_t jobCount = total / grainSize + (total % grainSize != 0 ? 1u : 0u);
        if (jobCount > static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max()))
        {
            throw std::overflow_error("JobSystem ParallelFor range requires too many jobs.");
        }

        struct CompletionState
        {
            explicit CompletionState(std::ptrdiff_t count)
                : latch(count)
            {
            }

            void SetException(std::exception_ptr value) noexcept
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (!exception)
                {
                    exception = std::move(value);
                }
            }

            std::latch latch;
            std::mutex mutex;
            std::exception_ptr exception;
        };

        auto completion = std::make_shared<CompletionState>(static_cast<std::ptrdiff_t>(jobCount));
        auto work = std::make_shared<std::decay_t<Fn>>(std::forward<Fn>(fn));

        for (std::size_t jobIndex = 0; jobIndex < jobCount; ++jobIndex)
        {
            const std::size_t jobBegin = begin + jobIndex * grainSize;
            const std::size_t jobEnd = jobBegin + std::min(grainSize, end - jobBegin);
            const bool queued = EnqueueJob([completion, jobBegin, jobEnd, work]() mutable
            {
                try
                {
                    for (std::size_t i = jobBegin; i < jobEnd; ++i)
                    {
                        (*work)(i);
                    }
                }
                catch (...)
                {
                    completion->SetException(std::current_exception());
                }

                completion->latch.count_down();
            }, JobLane::Normal);

            if (!queued)
            {
                completion->SetException(std::make_exception_ptr(
                    std::runtime_error("JobSystem is not running")));
                completion->latch.count_down();
            }
        }

        while (!completion->latch.try_wait())
        {
            if (TryExecuteOneJob())
            {
                continue;
            }

            completion->latch.wait();
        }

        if (completion->exception)
        {
            std::rethrow_exception(completion->exception);
        }
    }
}
