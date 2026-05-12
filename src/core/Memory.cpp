#include "neo/core/Memory.h"

#include <algorithm>
#include <cstring>
#include <new>

namespace Neo::Core
{
    namespace
    {
        constexpr std::size_t kPoolAlignment = alignof(std::max_align_t);
        constexpr std::size_t kMinimumGrowthThreshold = 1024 * 1024; // 1MB minimum growth
    }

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

            const std::size_t doubledCapacity = storage_.size() * 2;
            const std::size_t growthAmount = doubledCapacity - storage_.size();
            const std::size_t effectiveGrowth = std::max(growthAmount, kMinimumGrowthThreshold);
            const std::size_t newCapacity = std::max(storage_.size() + effectiveGrowth, newOffset);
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

    bool LinearArena::WouldAllocationFit(std::size_t size, std::size_t alignment) const noexcept
    {
        if (size == 0 || storage_.empty())
        {
            return false;
        }

        const std::size_t base = reinterpret_cast<std::size_t>(storage_.data());
        const std::size_t current = base + offset_;
        const std::size_t aligned = (current + alignment - 1) & ~(alignment - 1);
        const std::size_t newOffset = aligned - base + size;
        return newOffset <= storage_.size();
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
        // First check if allocation fits without resizing (fast path)
        {
            std::lock_guard<SpinLock> lock(lock_);
            if (arena_.WouldAllocationFit(size, alignment))
            {
                return arena_.Allocate(size, alignment);
            }
        }

        // Allocation doesn't fit - need to resize (slow path, done outside lock)
        // Estimate required capacity with alignment overhead
        std::size_t currentUsed = 0;
        std::size_t currentCapacity = 0;
        {
            std::lock_guard<SpinLock> lock(lock_);
            currentUsed = arena_.Used();
            currentCapacity = arena_.Capacity();
        }

        // Calculate required capacity with alignment padding
        const std::size_t requiredCapacity = currentUsed + size + alignment;
        const std::size_t newCapacity = std::max(currentCapacity * 2, requiredCapacity);

        // Reserve with exponential growth (this may trigger resize, done outside lock)
        Reserve(newCapacity);

        // Now allocate with lock held
        std::lock_guard<SpinLock> lock(lock_);
        return arena_.Allocate(size, alignment);
    }

    std::size_t ConcurrentLinearArena::Capacity() const noexcept
    {
        std::lock_guard<SpinLock> lock(lock_);
        return arena_.Capacity();
    }

    std::size_t ConcurrentLinearArena::Used() const noexcept
    {
        std::lock_guard<SpinLock> lock(lock_);
        return arena_.Used();
    }

    std::size_t FixedBlockPool::AlignUp(std::size_t value, std::size_t alignment) noexcept
    {
        if (alignment == 0)
        {
            return value;
        }

        return (value + alignment - 1) & ~(alignment - 1);
    }

    FixedBlockPool::FixedBlockPool(std::size_t blockSize, std::size_t initialBlockCount)
    {
        blockSize_ = AlignUp(std::max(blockSize, sizeof(void*)), kPoolAlignment);
        if (initialBlockCount > 0)
        {
            Reserve(initialBlockCount);
        }
    }

    void FixedBlockPool::Reserve(std::size_t blockCount)
    {
        if (blockSize_ == 0 || blockCount == 0)
        {
            return;
        }

        AddChunk(blockCount);
    }

    void FixedBlockPool::Reset()
    {
        freeList_ = nullptr;
        available_ = 0;

        for (auto chunkIt = chunks_.rbegin(); chunkIt != chunks_.rend(); ++chunkIt)
        {
            std::byte* memory = chunkIt->memory.get();
            for (std::size_t i = 0; i < chunkIt->blockCount; ++i)
            {
                void* block = memory + (i * blockSize_);
                *reinterpret_cast<void**>(block) = freeList_;
                freeList_ = block;
                ++available_;
            }
        }
    }

    void* FixedBlockPool::Allocate()
    {
        if (blockSize_ == 0)
        {
            return nullptr;
        }

        if (freeList_ == nullptr)
        {
            AddChunk(defaultChunkBlockCount_);
        }

        if (freeList_ == nullptr)
        {
            return nullptr;
        }

        void* block = freeList_;
        freeList_ = *reinterpret_cast<void**>(freeList_);
        --available_;
        return block;
    }

    void FixedBlockPool::Free(void* block) noexcept
    {
        if (block == nullptr)
        {
            return;
        }

        *reinterpret_cast<void**>(block) = freeList_;
        freeList_ = block;
        ++available_;
    }

    std::size_t FixedBlockPool::BlockSize() const noexcept
    {
        return blockSize_;
    }

    std::size_t FixedBlockPool::Capacity() const noexcept
    {
        return capacity_;
    }

    std::size_t FixedBlockPool::Available() const noexcept
    {
        return available_;
    }

    std::size_t FixedBlockPool::Used() const noexcept
    {
        return capacity_ - available_;
    }

    void FixedBlockPool::AddChunk(std::size_t blockCount)
    {
        const std::size_t clampedBlockCount = std::max<std::size_t>(blockCount, 1);
        Chunk chunk{};
        chunk.blockCount = clampedBlockCount;
        chunk.memory = std::make_unique<std::byte[]>(blockSize_ * clampedBlockCount);
        std::byte* memory = chunk.memory.get();
        for (std::size_t i = 0; i < clampedBlockCount; ++i)
        {
            void* block = memory + (i * blockSize_);
            *reinterpret_cast<void**>(block) = freeList_;
            freeList_ = block;
            ++available_;
        }

        capacity_ += clampedBlockCount;
        chunks_.push_back(std::move(chunk));
    }

    ConcurrentFixedBlockPool::ConcurrentFixedBlockPool(std::size_t blockSize, std::size_t initialBlockCount)
        : pool_(blockSize, initialBlockCount)
    {
    }

    void ConcurrentFixedBlockPool::Reserve(std::size_t blockCount)
    {
        std::lock_guard<SpinLock> lock(lock_);
        pool_.Reserve(blockCount);
    }

    void ConcurrentFixedBlockPool::Reset()
    {
        std::lock_guard<SpinLock> lock(lock_);
        pool_.Reset();
    }

    void* ConcurrentFixedBlockPool::Allocate()
    {
        std::lock_guard<SpinLock> lock(lock_);
        return pool_.Allocate();
    }

    void ConcurrentFixedBlockPool::Free(void* block) noexcept
    {
        std::lock_guard<SpinLock> lock(lock_);
        pool_.Free(block);
    }

    std::size_t ConcurrentFixedBlockPool::BlockSize() const noexcept
    {
        std::lock_guard<SpinLock> lock(lock_);
        return pool_.BlockSize();
    }

    std::size_t ConcurrentFixedBlockPool::Capacity() const noexcept
    {
        std::lock_guard<SpinLock> lock(lock_);
        return pool_.Capacity();
    }

    std::size_t ConcurrentFixedBlockPool::Available() const noexcept
    {
        std::lock_guard<SpinLock> lock(lock_);
        return pool_.Available();
    }

    std::size_t ConcurrentFixedBlockPool::Used() const noexcept
    {
        std::lock_guard<SpinLock> lock(lock_);
        return pool_.Used();
    }

    FrameArena::FrameArena(std::size_t capacityPerFrame)
        : arenas_{ LinearArena(capacityPerFrame), LinearArena(capacityPerFrame) }
    {
    }

    void FrameArena::BeginFrame()
    {
        lastUsed_ = arenas_[currentIndex_].Used();
        lastCapacity_ = arenas_[currentIndex_].Capacity();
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

    std::size_t FrameArena::CurrentUsed() const noexcept
    {
        return arenas_[currentIndex_].Used();
    }

    std::size_t FrameArena::CurrentCapacity() const noexcept
    {
        return arenas_[currentIndex_].Capacity();
    }

    std::size_t FrameArena::PreviousUsed() const noexcept
    {
        return lastUsed_;
    }

    std::size_t FrameArena::PreviousCapacity() const noexcept
    {
        return lastCapacity_;
    }

    std::size_t FrameArena::CurrentIndex() const noexcept
    {
        return currentIndex_;
    }
}
