#include "neo/core/JobSystem.h"

#include "neo/core/Log.h"
#include "neo/core/Platform.h"

#include <limits>

namespace Neo::Core
{
    namespace
    {
        constexpr std::uint32_t kInvalidWorkerIndex = std::numeric_limits<std::uint32_t>::max();

        thread_local std::uint32_t g_workerIndex = kInvalidWorkerIndex;
    }

    struct JobSystem::WorkerQueue
    {
        std::mutex mutex;
        std::deque<std::function<void()>> jobs;
    };

    JobSystem::JobSystem(std::uint32_t workerCount)
    {
        Start(workerCount);
    }

    JobSystem::~JobSystem()
    {
        Shutdown();
    }

    void JobSystem::Start(std::uint32_t workerCount)
    {
        if (!workers_.empty())
        {
            NEO_LOG_DEBUG("Jobs", "Start called while the JobSystem is already running.");
            return;
        }

        stopping_.store(false, std::memory_order_release);

        if (workerCount == 0)
        {
            const SystemInfo info = Platform::QuerySystemInfo();
            workerCount = info.hardwareThreads > 1 ? info.hardwareThreads - 1 : 1;
        }

        NEO_LOG_INFOF("Jobs", "Starting JobSystem with %u worker(s).", workerCount);

        workerCount_ = workerCount;
        workerQueues_.clear();
        workerQueues_.reserve(workerCount_);
        for (std::uint32_t i = 0; i < workerCount_; ++i)
        {
            workerQueues_.push_back(std::make_unique<WorkerQueue>());
        }

        workerExecutedJobs_ = std::make_unique<std::atomic<std::uint64_t>[]>(workerCount_);
        workerStolenJobs_ = std::make_unique<std::atomic<std::uint64_t>[]>(workerCount_);
        for (std::uint32_t i = 0; i < workerCount_; ++i)
        {
            workerExecutedJobs_[i].store(0, std::memory_order_release);
            workerStolenJobs_[i].store(0, std::memory_order_release);
        }

        totalEnqueuedJobs_.store(0, std::memory_order_release);
        totalCompletedJobs_.store(0, std::memory_order_release);
        totalStolenJobs_.store(0, std::memory_order_release);
        externalJobs_.store(0, std::memory_order_release);

        workers_.reserve(workerCount_);
        for (std::uint32_t i = 0; i < workerCount_; ++i)
        {
            workers_.emplace_back([this, i]()
            {
                WorkerLoop(i);
            });
        }
        NEO_LOG_INFO("Jobs", "JobSystem workers started.");
    }

    void JobSystem::Shutdown()
    {
        if (workers_.empty() && workerQueues_.empty())
        {
            return;
        }

        NEO_LOG_INFOF("Jobs", "Stopping JobSystem. PendingJobs=%llu.", static_cast<unsigned long long>(PendingJobs()));
        bool wasStopping = false;
        {
            std::lock_guard<std::mutex> lock(wakeMutex_);
            wasStopping = stopping_.exchange(true, std::memory_order_acq_rel);
        }
        if (!wasStopping)
        {
            cv_.notify_all();
        }

        for (std::thread& worker : workers_)
        {
            if (worker.joinable())
            {
                worker.join();
            }
        }
        workers_.clear();

        {
            std::lock_guard<std::mutex> lock(globalMutex_);
            globalJobs_.clear();
        }

        workerQueues_.clear();
        workerCount_ = 0;
        pendingJobs_.store(0, std::memory_order_release);
        pendingJobs_.notify_all();
        workerExecutedJobs_.reset();
        workerStolenJobs_.reset();
        NEO_LOG_INFO("Jobs", "JobSystem stopped.");
    }

    void JobSystem::WaitIdle()
    {
        for (;;)
        {
            const std::uint64_t pendingJobs = pendingJobs_.load(std::memory_order_acquire);
            if (pendingJobs == 0)
            {
                return;
            }

            if (TryExecuteOneJob())
            {
                continue;
            }

            pendingJobs_.wait(pendingJobs, std::memory_order_acquire);
        }
    }

    std::uint32_t JobSystem::WorkerCount() const noexcept
    {
        return workerCount_;
    }

    std::uint64_t JobSystem::PendingJobs() const noexcept
    {
        return pendingJobs_.load(std::memory_order_acquire);
    }

    JobSystem::Statistics JobSystem::Stats() const noexcept
    {
        Statistics stats{};
        stats.workerCount = workerCount_;
        stats.pendingJobs = pendingJobs_.load(std::memory_order_acquire);
        stats.totalEnqueuedJobs = totalEnqueuedJobs_.load(std::memory_order_acquire);
        stats.totalCompletedJobs = totalCompletedJobs_.load(std::memory_order_acquire);
        stats.totalStolenJobs = totalStolenJobs_.load(std::memory_order_acquire);
        stats.externalJobs = externalJobs_.load(std::memory_order_acquire);
        stats.workers.resize(workerQueues_.size());

        for (std::size_t i = 0; i < workerQueues_.size(); ++i)
        {
            stats.workers[i].executedJobs = workerExecutedJobs_[i].load(std::memory_order_acquire);
            stats.workers[i].stolenJobs = workerStolenJobs_[i].load(std::memory_order_acquire);
        }

        return stats;
    }

    bool JobSystem::TryExecuteOneJob()
    {
        std::function<void()> job;
        const std::uint32_t currentWorker = g_workerIndex;
        const bool hasWorkerQueue = currentWorker < workerQueues_.size();
        const std::uint32_t searchStart = hasWorkerQueue ? currentWorker : 0;
        bool stoleJob = false;

        if (hasWorkerQueue)
        {
            WorkerQueue& workerQueue = *workerQueues_[currentWorker];
            {
                std::lock_guard<std::mutex> lock(workerQueue.mutex);
                if (!workerQueue.jobs.empty())
                {
                    job = std::move(workerQueue.jobs.back());
                    workerQueue.jobs.pop_back();
                }
            }
        }

        if (!job)
        {
            {
                std::lock_guard<std::mutex> lock(globalMutex_);
                if (!globalJobs_.empty())
                {
                    job = std::move(globalJobs_.front());
                    globalJobs_.pop_front();
                }
            }
        }

        if (!job)
        {
            const std::uint32_t queueCount = static_cast<std::uint32_t>(workerQueues_.size());
            if (queueCount == 0)
            {
                return false;
            }

            for (std::uint32_t offset = 0; offset < queueCount; ++offset)
            {
                const std::uint32_t victimIndex = (searchStart + offset + 1) % queueCount;
                if (hasWorkerQueue && victimIndex == currentWorker)
                {
                    continue;
                }

                WorkerQueue& victim = *workerQueues_[victimIndex];
                if (std::unique_lock<std::mutex> lock(victim.mutex, std::try_to_lock); lock.owns_lock())
                {
                    if (!victim.jobs.empty())
                    {
                        job = std::move(victim.jobs.front());
                        victim.jobs.pop_front();
                        stoleJob = true;
                        break;
                    }
                }
            }
        }

        if (!job)
        {
            return false;
        }

        try
        {
            job();
        }
        catch (const std::exception& exception)
        {
            NEO_LOG_ERRORF("Jobs", "JobSystem job threw an exception: %s", exception.what());
        }
        catch (...)
        {
            NEO_LOG_ERROR("Jobs", "JobSystem job threw an unknown exception.");
        }

        totalCompletedJobs_.fetch_add(1, std::memory_order_acq_rel);
        if (hasWorkerQueue)
        {
            workerExecutedJobs_[currentWorker].fetch_add(1, std::memory_order_acq_rel);
            if (stoleJob)
            {
                workerStolenJobs_[currentWorker].fetch_add(1, std::memory_order_acq_rel);
                totalStolenJobs_.fetch_add(1, std::memory_order_acq_rel);
            }
        }
        else
        {
            externalJobs_.fetch_add(1, std::memory_order_acq_rel);
        }

        pendingJobs_.fetch_sub(1, std::memory_order_acq_rel);
        pendingJobs_.notify_all();

        return true;
    }

    bool JobSystem::EnqueueJob(std::function<void()> job)
    {
        if (!job)
        {
            return true;
        }

        std::unique_lock<std::mutex> wakeLock(wakeMutex_);
        if (stopping_.load(std::memory_order_acquire))
        {
            NEO_LOG_WARNING("Jobs", "Rejected a job because the JobSystem is stopping.");
            return false;
        }

        if (workerQueues_.empty())
        {
            NEO_LOG_WARNING("Jobs", "Rejected a job because the JobSystem has no workers.");
            return false;
        }

        const std::uint32_t currentWorker = g_workerIndex;
        if (currentWorker < workerQueues_.size())
        {
            WorkerQueue& workerQueue = *workerQueues_[currentWorker];
            std::lock_guard<std::mutex> lock(workerQueue.mutex);
            workerQueue.jobs.push_back(std::move(job));
        }
        else
        {
            const std::uint32_t queueIndex = externalJobRoundRobin_.fetch_add(1, std::memory_order_relaxed) % workerQueues_.size();
            WorkerQueue& workerQueue = *workerQueues_[queueIndex];
            std::lock_guard<std::mutex> lock(workerQueue.mutex);
            workerQueue.jobs.push_back(std::move(job));
        }

        totalEnqueuedJobs_.fetch_add(1, std::memory_order_acq_rel);
        pendingJobs_.fetch_add(1, std::memory_order_acq_rel);
        pendingJobs_.notify_all();
        wakeLock.unlock();
        cv_.notify_one();
        return true;
    }

    void JobSystem::WorkerLoop(std::uint32_t workerIndex)
    {
        g_workerIndex = workerIndex;
        NEO_LOG_DEBUGF("Jobs", "Worker %u started.", workerIndex);

        for (;;)
        {
            if (TryExecuteOneJob())
            {
                continue;
            }

            bool shouldStop = false;
            {
                std::lock_guard<std::mutex> lock(wakeMutex_);
                shouldStop = stopping_.load(std::memory_order_acquire)
                    && pendingJobs_.load(std::memory_order_acquire) == 0;
            }

            if (shouldStop)
            {
                break;
            }

            std::unique_lock<std::mutex> lock(wakeMutex_);
            cv_.wait(lock, [this]()
            {
                return stopping_.load(std::memory_order_acquire) || pendingJobs_.load(std::memory_order_acquire) > 0;
            });
        }

        g_workerIndex = kInvalidWorkerIndex;
        NEO_LOG_DEBUGF("Jobs", "Worker %u stopped.", workerIndex);
    }
}
