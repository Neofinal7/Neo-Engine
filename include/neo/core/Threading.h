#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace Neo::Core
{
    class SpinLock
    {
    public:
        void lock() noexcept
        {
            while (flag_.test_and_set(std::memory_order_acquire))
            {
                std::this_thread::yield();
            }
        }

        void unlock() noexcept
        {
            flag_.clear(std::memory_order_release);
        }

    private:
        std::atomic_flag flag_ = ATOMIC_FLAG_INIT;
    };

    class ManualResetEvent
    {
    public:
        void Signal()
        {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                signaled_ = true;
            }
            cv_.notify_all();
        }

        void Reset()
        {
            std::lock_guard<std::mutex> lock(mutex_);
            signaled_ = false;
        }

        void Wait()
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this]()
            {
                return signaled_;
            });
        }

    private:
        std::mutex mutex_;
        std::condition_variable cv_;
        bool signaled_ = false;
    };
}
