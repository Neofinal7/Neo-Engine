#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

#include "neo/core/Threading.h"

namespace Neo::Core
{
    class LinearArena
    {
    public:
        explicit LinearArena(std::size_t capacity = 0);

        void Reserve(std::size_t capacity);
        void Reset() noexcept;
        void* Allocate(std::size_t size, std::size_t alignment = alignof(std::max_align_t));
        bool WouldAllocationFit(std::size_t size, std::size_t alignment = alignof(std::max_align_t)) const noexcept;

        template <typename T>
        T* AllocateArray(std::size_t count = 1)
        {
            if (count > std::numeric_limits<std::size_t>::max() / sizeof(T))
            {
                return nullptr;
            }
            return static_cast<T*>(Allocate(sizeof(T) * count, alignof(T)));
        }

        std::size_t Capacity() const noexcept;
        std::size_t Used() const noexcept;

    private:
        struct Chunk
        {
            std::unique_ptr<std::byte[]> storage;
            std::size_t capacity = 0;
            std::size_t used = 0;
        };

        void AddChunk(std::size_t capacity);

        std::vector<Chunk> chunks_;
        std::size_t capacity_ = 0;
        std::size_t offset_ = 0;
        std::size_t currentChunkIndex_ = 0;
    };

    class ConcurrentLinearArena
    {
    public:
        explicit ConcurrentLinearArena(std::size_t capacity = 0);

        void Reserve(std::size_t capacity);
        void Reset();
        void* Allocate(std::size_t size, std::size_t alignment = alignof(std::max_align_t));
        std::size_t Capacity() const noexcept;
        std::size_t Used() const noexcept;

    private:
        mutable SpinLock lock_;
        LinearArena arena_;
    };

    class FixedBlockPool
    {
    public:
        explicit FixedBlockPool(std::size_t blockSize = 0, std::size_t initialBlockCount = 0);

        void Reserve(std::size_t blockCount);
        void Reset();
        void* Allocate();
        void Free(void* block) noexcept;

        std::size_t BlockSize() const noexcept;
        std::size_t Capacity() const noexcept;
        std::size_t Available() const noexcept;
        std::size_t Used() const noexcept;

    private:
        struct Chunk
        {
            std::unique_ptr<std::byte[]> memory;
            std::unique_ptr<std::uint8_t[]> allocated;
            std::size_t blockCount = 0;
        };

        static std::size_t AlignUp(std::size_t value, std::size_t alignment) noexcept;
        bool OwnsBlock(void* block) const noexcept;
        void AddChunk(std::size_t blockCount);

        std::vector<Chunk> chunks_;
        void* freeList_ = nullptr;
        std::size_t blockSize_ = 0;
        std::size_t defaultChunkBlockCount_ = 64;
        std::size_t capacity_ = 0;
        std::size_t available_ = 0;
    };

    class ConcurrentFixedBlockPool
    {
    public:
        explicit ConcurrentFixedBlockPool(std::size_t blockSize = 0, std::size_t initialBlockCount = 0);

        void Reserve(std::size_t blockCount);
        void Reset();
        void* Allocate();
        void Free(void* block) noexcept;

        std::size_t BlockSize() const noexcept;
        std::size_t Capacity() const noexcept;
        std::size_t Available() const noexcept;
        std::size_t Used() const noexcept;

    private:
        mutable SpinLock lock_;
        FixedBlockPool pool_;
    };

    class FrameArena
    {
    public:
        explicit FrameArena(std::size_t capacityPerFrame = 2 * 1024 * 1024);

        void BeginFrame();
        LinearArena& Current();
        const LinearArena& Current() const;
        std::size_t CurrentUsed() const noexcept;
        std::size_t CurrentCapacity() const noexcept;
        std::size_t PreviousUsed() const noexcept;
        std::size_t PreviousCapacity() const noexcept;
        std::size_t CurrentIndex() const noexcept;

    private:
        std::array<LinearArena, 2> arenas_;
        std::size_t currentIndex_ = 0;
        std::size_t lastUsed_ = 0;
        std::size_t lastCapacity_ = 0;
    };
}
