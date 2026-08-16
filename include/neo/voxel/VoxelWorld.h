#pragma once

#include "neo/rendering/ProceduralMesh.h"
#include "neo/voxel/VoxelRaycast.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace Neo::Core
{
    class JobSystem;
}

namespace Neo::Voxel
{
    enum class BlockType : std::uint8_t
    {
        Air = 0,
        Grass = 1,
        Dirt = 2,
        Stone = 3,
        Wood = 4,
        Leaves = 5,
        Glass = 6,
        Sand = 7,
        Water = 8,
        Flower = 9,
        Count
    };

    struct BlockProperties
    {
        bool isSolid = true;
        bool isTransparent = false;
        std::array<float, 4> topColor{ 1.0f, 1.0f, 1.0f, 1.0f };
        std::array<float, 4> sideColor{ 1.0f, 1.0f, 1.0f, 1.0f };
        std::array<float, 4> bottomColor{ 1.0f, 1.0f, 1.0f, 1.0f };
    };

    const BlockProperties& GetBlockProperties(BlockType type) noexcept;

    inline constexpr int kChunkSizeX = 16;
    inline constexpr int kChunkSizeY = 16;
    inline constexpr int kChunkSizeZ = 16;
    inline constexpr int kChunkVolume = kChunkSizeX * kChunkSizeY * kChunkSizeZ;

    struct ChunkCoord
    {
        int x = 0;
        int y = 0;
        int z = 0;

        bool operator==(const ChunkCoord& other) const noexcept
        {
            return x == other.x && y == other.y && z == other.z;
        }
    };

    struct ChunkCoordHash
    {
        std::size_t operator()(const ChunkCoord& c) const noexcept
        {
            std::size_t h = static_cast<std::size_t>(c.x * 73856093);
            h ^= static_cast<std::size_t>(c.y * 19349663);
            h ^= static_cast<std::size_t>(c.z * 83492791);
            return h;
        }
    };

    struct VoxelChunk
    {
        ChunkCoord coord{};
        std::array<std::uint8_t, kChunkVolume> blocks{};
        
        Rendering::ProceduralMeshData cpuMesh{};
        Rendering::ProceduralMeshData cpuCutoutMesh{};
        
        Rendering::DynamicMeshBuffer gpuOpaqueMesh{};
        Rendering::DynamicMeshBuffer gpuCutoutMesh{};

        std::atomic<bool> isDirty = true;
        std::atomic<bool> isMeshing = false;
        std::atomic<bool> hasCpuMeshReady = false;
        bool hasGpuMesh = false;

        std::uint8_t GetBlockLocal(int x, int y, int z) const noexcept
        {
            if (x < 0 || x >= kChunkSizeX || y < 0 || y >= kChunkSizeY || z < 0 || z >= kChunkSizeZ)
            {
                return static_cast<std::uint8_t>(BlockType::Air);
            }
            return blocks[x + y * kChunkSizeX + z * kChunkSizeX * kChunkSizeY];
        }

        void SetBlockLocal(int x, int y, int z, std::uint8_t block) noexcept
        {
            if (x >= 0 && x < kChunkSizeX && y >= 0 && y < kChunkSizeY && z >= 0 && z < kChunkSizeZ)
            {
                blocks[x + y * kChunkSizeX + z * kChunkSizeX * kChunkSizeY] = block;
                isDirty = true;
            }
        }
    };

    class VoxelWorld
    {
    public:
        VoxelWorld();
        ~VoxelWorld();

        void Clear();

        std::uint8_t GetBlock(int worldX, int worldY, int worldZ) const;
        void SetBlock(int worldX, int worldY, int worldZ, BlockType block);

        std::shared_ptr<VoxelChunk> GetOrCreateChunk(int chunkX, int chunkY, int chunkZ);
        std::shared_ptr<VoxelChunk> GetChunk(int chunkX, int chunkY, int chunkZ) const;

        void GenerateProceduralWorld(int radiusX, int radiusZ, int heightChunks = 4);

        void GenerateChunkMesh(VoxelChunk& chunk);

        void UpdateMeshes(
            Neo::Core::JobSystem* jobSystem,
            ID3D12Device* device,
            ID3D12GraphicsCommandList* commandList,
            std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>* outStagingGarbage);

        VoxelRaycastHit Raycast(const std::array<float, 3>& origin, const std::array<float, 3>& direction, float maxDistance = 8.0f) const;

        bool BreakBlock(const VoxelRaycastHit& hit);
        bool PlaceBlock(const VoxelRaycastHit& hit, BlockType block);

        const std::unordered_map<ChunkCoord, std::shared_ptr<VoxelChunk>, ChunkCoordHash>& Chunks() const noexcept { return chunks_; }

    private:
        mutable std::mutex chunksMutex_{};
        std::unordered_map<ChunkCoord, std::shared_ptr<VoxelChunk>, ChunkCoordHash> chunks_{};
    };
}
