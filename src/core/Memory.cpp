#include "neo/core/Memory.h"

#include <algorithm>
#include <cstring>

namespace Neo::Core
{
    LinearArena::LinearArena(std::size_t capacity)
    {
        Reserve(capacity);
    }

    void LinearArena::Reserve(std::size_t capacity)
    {
        storage_.resize(capacity);
        offset_ = 0;
    }

    void LinearArena::Reset() noexcept
    {
        offset_ = 0;
    }

    void* LinearArena::Allocate(std::size_t size, std::size_t alignment)
    {
        if (size == 0)
        {
            return nullptr;
        }

        if (storage_.empty())
        {
            storage_.resize(std::max<std::size_t>(size, 1024));
        }

        for (;;)
        {
            const std::size_t base = reinterpret_cast<std::size_t>(storage_.data());
            const std::size_t current = base + offset_;
            const std::size_t aligned = (current + alignment - 1) & ~(alignment - 1);
            const std::size_t newOffset = aligned - base + size;
            if (newOffset <= storage_.size())
            {
                offset_ = newOffset;
                return reinterpret_cast<void*>(aligned);
            }

            const std::size_t newCapacity = std::max<std::size_t>(storage_.size() * 2, newOffset);
            storage_.resize(newCapacity);
        }
    }

    std::size_t LinearArena::Capacity() const noexcept
    {
        return storage_.size();
    }

    std::size_t LinearArena::Used() const noexcept
    {
        return offset_;
    }

    ConcurrentLinearArena::ConcurrentLinearArena(std::size_t capacity)
        : arena_(capacity)
    {
    }

    void ConcurrentLinearArena::Reserve(std::size_t capacity)
    {
        std::lock_guard<SpinLock> lock(lock_);
        arena_.Reserve(capacity);
    }

    void ConcurrentLinearArena::Reset()
    {
        std::lock_guard<SpinLock> lock(lock_);
        arena_.Reset();
    }

    void* ConcurrentLinearArena::Allocate(std::size_t size, std::size_t alignment)
    {
        std::lock_guard<SpinLock> lock(lock_);
        return arena_.Allocate(size, alignment);
    }

    FrameArena::FrameArena(std::size_t capacityPerFrame)
        : arenas_{ LinearArena(capacityPerFrame), LinearArena(capacityPerFrame) }
    {
    }

    void FrameArena::BeginFrame()
    {
        currentIndex_ = (currentIndex_ + 1) % arenas_.size();
        arenas_[currentIndex_].Reset();
    }

    LinearArena& FrameArena::Current()
    {
        return arenas_[currentIndex_];
    }

    const LinearArena& FrameArena::Current() const
    {
        return arenas_[currentIndex_];
    }
}
