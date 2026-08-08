#include "neo/core/Memory.h"
#include "neo/core/Log.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <new>

namespace Neo::Core
{
    namespace
    {
        constexpr std::size_t kPoolAlignment = alignof(std::max_align_t);
        constexpr std::size_t kMinimumGrowthThreshold = 1024 * 1024; // 1MB minimum growth

        bool IsPowerOfTwo(std::size_t value) noexcept
        {
            return value != 0 && (value & (value - 1)) == 0;
        }

        bool TryAlignAddress(std::uintptr_t address, std::size_t alignment, std::uintptr_t& outAligned) noexcept
        {
            if (!IsPowerOfTwo(alignment))
            {
                return false;
            }

            const std::uintptr_t mask = static_cast<std::uintptr_t>(alignment - 1);
            if (address > std::numeric_limits<std::uintptr_t>::max() - mask)
            {
                return false;
            }

            outAligned = (address + mask) & ~mask;
            return outAligned >= address;
        }
    }

    LinearArena::LinearArena(std::size_t capacity)
    {
        Reserve(capacity);
    }

    void LinearArena::Reserve(std::size_t capacity)
    {
        chunks_.clear();
        capacity_ = 0;
        offset_ = 0;
        currentChunkIndex_ = 0;
        if (capacity > 0)
        {
            AddChunk(capacity);
        }
    }

    void LinearArena::Reset() noexcept
    {
        offset_ = 0;
        currentChunkIndex_ = 0;
        for (Chunk& chunk : chunks_)
        {
            chunk.used = 0;
        }
    }

    void* LinearArena::Allocate(std::size_t size, std::size_t alignment)
    {
        if (size == 0)
        {
            return nullptr;
        }

        if (!IsPowerOfTwo(alignment))
        {
            throw std::invalid_argument("LinearArena alignment must be a non-zero power of two.");
        }

        for (;;)
        {
            if (chunks_.empty())
            {
                const std::size_t alignmentPadding = alignment - 1;
                if (size > std::numeric_limits<std::size_t>::max() - alignmentPadding)
                {
                    throw std::bad_alloc();
                }
                AddChunk(std::max<std::size_t>(size + alignmentPadding, 1024));
            }

            Chunk& chunk = chunks_[currentChunkIndex_];
            const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(chunk.storage.get());
            if (chunk.used <= chunk.capacity
                && base <= std::numeric_limits<std::uintptr_t>::max() - chunk.used)
            {
                const std::uintptr_t current = base + chunk.used;
                std::uintptr_t aligned = 0;
                if (TryAlignAddress(current, alignment, aligned))
                {
                    const std::uintptr_t padding = aligned - current;
                    const std::size_t remaining = chunk.capacity - chunk.used;
                    if (padding <= remaining && size <= remaining - static_cast<std::size_t>(padding))
                    {
                        const std::size_t consumed = static_cast<std::size_t>(padding) + size;
                        if (offset_ > std::numeric_limits<std::size_t>::max() - consumed)
                        {
                            throw std::bad_alloc();
                        }

                        chunk.used += consumed;
                        offset_ += consumed;
                        return reinterpret_cast<void*>(aligned);
                    }
                }
            }

            const std::size_t alignmentPadding = alignment - 1;
            if (size > std::numeric_limits<std::size_t>::max() - alignmentPadding)
            {
                throw std::bad_alloc();
            }

            const std::size_t requiredCapacity = size + alignmentPadding;
            const std::size_t previousCapacity = chunk.capacity;
            const std::size_t doubledCapacity = previousCapacity > std::numeric_limits<std::size_t>::max() / 2
                ? std::numeric_limits<std::size_t>::max()
                : previousCapacity * 2;
            const std::size_t newCapacity = std::max(requiredCapacity,
                std::max(doubledCapacity, kMinimumGrowthThreshold));
            AddChunk(newCapacity);
            currentChunkIndex_ = chunks_.size() - 1;
        }
    }

    std::size_t LinearArena::Capacity() const noexcept
    {
        return capacity_;
    }

    std::size_t LinearArena::Used() const noexcept
    {
        return offset_;
    }

    bool LinearArena::WouldAllocationFit(std::size_t size, std::size_t alignment) const noexcept
    {
        if (size == 0 || chunks_.empty())
        {
            return false;
        }

        if (!IsPowerOfTwo(alignment) || chunks_.empty())
        {
            return false;
        }

        const Chunk& chunk = chunks_[currentChunkIndex_];
        if (chunk.used > chunk.capacity)
        {
            return false;
        }

        const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(chunk.storage.get());
        if (base > std::numeric_limits<std::uintptr_t>::max() - chunk.used)
        {
            return false;
        }

        std::uintptr_t aligned = 0;
        if (!TryAlignAddress(base + chunk.used, alignment, aligned))
        {
            return false;
        }

        const std::uintptr_t padding = aligned - (base + chunk.used);
        const std::size_t remaining = chunk.capacity - chunk.used;
        return padding <= remaining && size <= remaining - static_cast<std::size_t>(padding);
    }

    void LinearArena::AddChunk(std::size_t capacity)
    {
        if (capacity == 0)
        {
            return;
        }

        if (capacity_ > std::numeric_limits<std::size_t>::max() - capacity)
        {
            throw std::bad_alloc();
        }

        Chunk chunk{};
        chunk.storage = std::make_unique<std::byte[]>(capacity);
        chunk.capacity = capacity;
        chunks_.push_back(std::move(chunk));
        capacity_ += capacity;
        NEO_LOG_DEBUGF("Memory", "Linear arena chunk allocated: bytes=%zu total_capacity=%zu chunks=%zu.",
            capacity, capacity_, chunks_.size());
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

        const std::size_t remainder = value % alignment;
        if (remainder == 0)
        {
            return value;
        }

        const std::size_t increment = alignment - remainder;
        if (value > std::numeric_limits<std::size_t>::max() - increment)
        {
            return std::numeric_limits<std::size_t>::max();
        }

        return value + increment;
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
            std::fill_n(chunkIt->allocated.get(), chunkIt->blockCount, static_cast<std::uint8_t>(0));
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
        for (Chunk& chunk : chunks_)
        {
            const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(chunk.memory.get());
            const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(block);
            const std::uintptr_t byteCount = static_cast<std::uintptr_t>(chunk.blockCount * blockSize_);
            if (address >= start && address < start + byteCount)
            {
                const std::size_t index = static_cast<std::size_t>((address - start) / blockSize_);
                chunk.allocated[index] = 1;
                break;
            }
        }
        --available_;
        return block;
    }

    void FixedBlockPool::Free(void* block) noexcept
    {
        if (block == nullptr || !OwnsBlock(block))
        {
            return;
        }

        const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(block);
        for (Chunk& chunk : chunks_)
        {
            const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(chunk.memory.get());
            if (address < start)
            {
                continue;
            }

            const std::uintptr_t offset = address - start;
            const std::uintptr_t byteCount = static_cast<std::uintptr_t>(chunk.blockCount * blockSize_);
            if (offset >= byteCount || (offset % blockSize_) != 0)
            {
                continue;
            }

            const std::size_t index = static_cast<std::size_t>(offset / blockSize_);
            if (chunk.allocated[index] == 0)
            {
                return;
            }

            chunk.allocated[index] = 0;
            break;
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
        return available_ <= capacity_ ? capacity_ - available_ : 0;
    }

    void FixedBlockPool::AddChunk(std::size_t blockCount)
    {
        const std::size_t clampedBlockCount = std::max<std::size_t>(blockCount, 1);
        if (blockSize_ == 0
            || clampedBlockCount > std::numeric_limits<std::size_t>::max() / blockSize_
            || capacity_ > std::numeric_limits<std::size_t>::max() - clampedBlockCount)
        {
            throw std::bad_alloc();
        }

        Chunk chunk{};
        chunk.blockCount = clampedBlockCount;
        chunk.memory = std::make_unique<std::byte[]>(blockSize_ * clampedBlockCount);
        chunk.allocated = std::make_unique<std::uint8_t[]>(clampedBlockCount);
        std::fill_n(chunk.allocated.get(), clampedBlockCount, static_cast<std::uint8_t>(0));

        // Publish the chunk before linking its blocks into the free list.
        // vector::push_back may throw while growing the chunk table; changing
        // freeList_ or available_ before that point would leave dangling free
        // list nodes if the allocation failed.
        chunks_.push_back(std::move(chunk));
        Chunk& storedChunk = chunks_.back();
        std::byte* memory = storedChunk.memory.get();
        for (std::size_t i = 0; i < clampedBlockCount; ++i)
        {
            void* block = memory + (i * blockSize_);
            *reinterpret_cast<void**>(block) = freeList_;
            freeList_ = block;
            ++available_;
        }

        capacity_ += clampedBlockCount;
        NEO_LOG_DEBUGF("Memory", "Fixed block pool chunk allocated: block_size=%zu blocks=%zu total_blocks=%zu.",
            blockSize_, clampedBlockCount, capacity_);
    }

    bool FixedBlockPool::OwnsBlock(void* block) const noexcept
    {
        if (block == nullptr || blockSize_ == 0)
        {
            return false;
        }

        const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(block);
        for (const Chunk& chunk : chunks_)
        {
            const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(chunk.memory.get());
            if (chunk.blockCount > std::numeric_limits<std::uintptr_t>::max() / blockSize_)
            {
                continue;
            }

            const std::uintptr_t byteCount = static_cast<std::uintptr_t>(chunk.blockCount * blockSize_);
            if (start > std::numeric_limits<std::uintptr_t>::max() - byteCount)
            {
                continue;
            }

            const std::uintptr_t end = start + byteCount;
            if (address >= start && address < end && ((address - start) % blockSize_) == 0)
            {
                return true;
            }
        }

        return false;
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
