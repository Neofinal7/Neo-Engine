#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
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

        template <typename T>
        T* AllocateArray(std::size_t count = 1)
        {
            return static_cast<T*>(Allocate(sizeof(T) * count, alignof(T)));
        }

        std::size_t Capacity() const noexcept;
        std::size_t Used() const noexcept;

    private:
        std::vector<std::byte> storage_;
        std::size_t offset_ = 0;
    };

    class ConcurrentLinearArena
    {
    public:
        explicit ConcurrentLinearArena(std::size_t capacity = 0);

        void Reserve(std::size_t capacity);
        void Reset();
        void* Allocate(std::size_t size, std::size_t alignment = alignof(std::max_align_t));

    private:
        SpinLock lock_;
        LinearArena arena_;
    };

    class FrameArena
    {
    public:
        explicit FrameArena(std::size_t capacityPerFrame = 2 * 1024 * 1024);

        void BeginFrame();
        LinearArena& Current();
        const LinearArena& Current() const;

    private:
        std::array<LinearArena, 2> arenas_;
        std::size_t currentIndex_ = 0;
    };
}
