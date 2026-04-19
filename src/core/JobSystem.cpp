#include "neo/core/JobSystem.h"

#include "neo/core/Platform.h"

#include <algorithm>

namespace Neo::Core
{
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
            return;
        }

        stopping_ = false;

        if (workerCount == 0)
        {
            const SystemInfo info = Platform::QuerySystemInfo();
            workerCount = info.hardwareThreads > 1 ? info.hardwareThreads - 1 : 1;
        }

        workerCount_ = workerCount;
        workers_.reserve(workerCount_);
        for (std::uint32_t i = 0; i < workerCount_; ++i)
        {
            workers_.emplace_back([this]()
            {
                WorkerLoop();
            });
        }
    }

    void JobSystem::Shutdown()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }

        cv_.notify_all();
        for (std::thread& worker : workers_)
        {
            if (worker.joinable())
            {
                worker.join();
            }
        }
        workers_.clear();
        workerCount_ = 0;
    }

    void JobSystem::WaitIdle()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        idleCv_.wait(lock, [this]()
        {
            return jobs_.empty() && pendingJobs_ == 0;
        });
    }

    std::uint32_t JobSystem::WorkerCount() const noexcept
    {
        return workerCount_;
    }

    std::uint64_t JobSystem::PendingJobs() const noexcept
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return pendingJobs_;
    }

    void JobSystem::EnqueueJob(std::function<void()> job)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            jobs_.push_back(std::move(job));
            ++pendingJobs_;
        }

        cv_.notify_one();
    }

    void JobSystem::WorkerLoop()
    {
        for (;;)
        {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this]()
                {
                    return stopping_ || !jobs_.empty();
                });

                if (stopping_ && jobs_.empty())
                {
                    return;
                }

                job = std::move(jobs_.front());
                jobs_.pop_front();
            }

            job();

            std::lock_guard<std::mutex> lock(mutex_);
            --pendingJobs_;
            if (pendingJobs_ == 0 && jobs_.empty())
            {
                idleCv_.notify_all();
            }
        }
    }
}
