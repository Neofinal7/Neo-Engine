#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <immintrin.h>
#include <mutex>
#include <thread>

namespace Neo::Core
{
    class SpinLock
    {
    public:
        void lock() noexcept
        {
            std::uint32_t spinCount = 0;
            while (flag_.test_and_set(std::memory_order_acquire))
            {
                if (spinCount < 32)
                {
#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
                    _mm_pause();
#else
                    std::this_thread::yield();
#endif
                    ++spinCount;
                    continue;
                }

                flag_.wait(true, std::memory_order_relaxed);
                spinCount = 0;
            }
        }

        void unlock() noexcept
        {
            flag_.clear(std::memory_order_release);
            flag_.notify_one();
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
