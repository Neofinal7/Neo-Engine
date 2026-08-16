#include "neo/voxel/VoxelWorld.h"
#include "neo/core/JobSystem.h"
#include "neo/core/Log.h"

#include <cmath>
#include <algorithm>

namespace Neo::Voxel
{
    namespace
    {
        const BlockProperties sBlockProperties[] =
        {
            // Air = 0
            { false, true, { 0.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f, 0.0f } },
            // Grass = 1
            { true, false, { 0.38f, 0.72f, 0.28f, 1.0f }, { 0.45f, 0.36f, 0.26f, 1.0f }, { 0.40f, 0.28f, 0.18f, 1.0f } },
            // Dirt = 2
            { true, false, { 0.40f, 0.28f, 0.18f, 1.0f }, { 0.40f, 0.28f, 0.18f, 1.0f }, { 0.40f, 0.28f, 0.18f, 1.0f } },
            // Stone = 3
            { true, false, { 0.52f, 0.52f, 0.55f, 1.0f }, { 0.52f, 0.52f, 0.55f, 1.0f }, { 0.52f, 0.52f, 0.55f, 1.0f } },
            // Wood = 4
            { true, false, { 0.65f, 0.50f, 0.32f, 1.0f }, { 0.48f, 0.34f, 0.20f, 1.0f }, { 0.65f, 0.50f, 0.32f, 1.0f } },
            // Leaves = 5
            { true, true, { 0.22f, 0.62f, 0.20f, 1.0f }, { 0.22f, 0.62f, 0.20f, 1.0f }, { 0.22f, 0.62f, 0.20f, 1.0f } },
            // Glass = 6
            { true, true, { 0.85f, 0.95f, 1.0f, 0.5f }, { 0.85f, 0.95f, 1.0f, 0.5f }, { 0.85f, 0.95f, 1.0f, 0.5f } },
            // Sand = 7
            { true, false, { 0.86f, 0.82f, 0.58f, 1.0f }, { 0.86f, 0.82f, 0.58f, 1.0f }, { 0.86f, 0.82f, 0.58f, 1.0f } },
            // Water = 8
            { false, true, { 0.18f, 0.45f, 0.88f, 0.7f }, { 0.18f, 0.45f, 0.88f, 0.7f }, { 0.18f, 0.45f, 0.88f, 0.7f } },
            // Flower = 9
            { false, true, { 0.95f, 0.22f, 0.22f, 1.0f }, { 0.95f, 0.22f, 0.22f, 1.0f }, { 0.95f, 0.22f, 0.22f, 1.0f } }
        };

        // Smooth Ambient Occlusion calculator for voxel corners
        float ComputeVertexAO(bool side1, bool side2, bool corner)
        {
            if (side1 && side2)
            {
                return 0.25f; // Fully occluded internal corner
            }
            int count = (side1 ? 1 : 0) + (side2 ? 1 : 0) + (corner ? 1 : 0);
            switch (count)
            {
            case 0: return 1.00f; // Fully exposed
            case 1: return 0.75f;
            case 2: return 0.50f;
            default: return 0.25f;
            }
        }

        // Lightweight deterministic procedural noise function
        float ProceduralTerrainNoise(float x, float z)
        {
            const float s1 = std::sin(x * 0.045f) * std::cos(z * 0.045f) * 12.0f;
            const float s2 = std::sin(x * 0.09f + 1.2f) * std::cos(z * 0.09f + 0.7f) * 6.0f;
            const float s3 = std::sin(x * 0.18f + 2.5f) * std::sin(z * 0.18f + 1.8f) * 3.0f;
            return s1 + s2 + s3;
        }

        int FloorDiv(int a, int b)
        {
            return (a >= 0) ? (a / b) : ((a - b + 1) / b);
        }

        int ModPositive(int a, int b)
        {
            int m = a % b;
            return (m < 0) ? (m + b) : m;
        }
    }

    const BlockProperties& GetBlockProperties(BlockType type) noexcept
    {
        const std::size_t index = static_cast<std::size_t>(type);
        if (index < sizeof(sBlockProperties) / sizeof(sBlockProperties[0]))
        {
            return sBlockProperties[index];
        }
        return sBlockProperties[0];
    }

    VoxelWorld::VoxelWorld() = default;
    VoxelWorld::~VoxelWorld() = default;

    void VoxelWorld::Clear()
    {
        std::lock_guard<std::mutex> lock(chunksMutex_);
        chunks_.clear();
    }

    std::shared_ptr<VoxelChunk> VoxelWorld::GetOrCreateChunk(int chunkX, int chunkY, int chunkZ)
    {
        std::lock_guard<std::mutex> lock(chunksMutex_);
        const ChunkCoord coord{ chunkX, chunkY, chunkZ };
        auto it = chunks_.find(coord);
        if (it != chunks_.end())
        {
            return it->second;
        }

        auto chunk = std::make_shared<VoxelChunk>();
        chunk->coord = coord;
        chunks_[coord] = chunk;
        return chunk;
    }

    std::shared_ptr<VoxelChunk> VoxelWorld::GetChunk(int chunkX, int chunkY, int chunkZ) const
    {
        std::lock_guard<std::mutex> lock(chunksMutex_);
        const ChunkCoord coord{ chunkX, chunkY, chunkZ };
        auto it = chunks_.find(coord);
        if (it != chunks_.end())
        {
            return it->second;
        }
        return nullptr;
    }

    std::uint8_t VoxelWorld::GetBlock(int worldX, int worldY, int worldZ) const
    {
        const int cx = FloorDiv(worldX, kChunkSizeX);
        const int cy = FloorDiv(worldY, kChunkSizeY);
        const int cz = FloorDiv(worldZ, kChunkSizeZ);

        auto chunk = GetChunk(cx, cy, cz);
        if (chunk == nullptr)
        {
            return static_cast<std::uint8_t>(BlockType::Air);
        }

        const int lx = ModPositive(worldX, kChunkSizeX);
        const int ly = ModPositive(worldY, kChunkSizeY);
        const int lz = ModPositive(worldZ, kChunkSizeZ);

        return chunk->GetBlockLocal(lx, ly, lz);
    }

    void VoxelWorld::SetBlock(int worldX, int worldY, int worldZ, BlockType block)
    {
        const int cx = FloorDiv(worldX, kChunkSizeX);
        const int cy = FloorDiv(worldY, kChunkSizeY);
        const int cz = FloorDiv(worldZ, kChunkSizeZ);

        auto chunk = GetOrCreateChunk(cx, cy, cz);
        const int lx = ModPositive(worldX, kChunkSizeX);
        const int ly = ModPositive(worldY, kChunkSizeY);
        const int lz = ModPositive(worldZ, kChunkSizeZ);

        chunk->SetBlockLocal(lx, ly, lz, static_cast<std::uint8_t>(block));

        // Mark neighbor chunks dirty if block is on chunk boundary
        if (lx == 0) { auto neighbor = GetChunk(cx - 1, cy, cz); if (neighbor) neighbor->isDirty = true; }
        if (lx == kChunkSizeX - 1) { auto neighbor = GetChunk(cx + 1, cy, cz); if (neighbor) neighbor->isDirty = true; }
        if (ly == 0) { auto neighbor = GetChunk(cx, cy - 1, cz); if (neighbor) neighbor->isDirty = true; }
        if (ly == kChunkSizeY - 1) { auto neighbor = GetChunk(cx, cy + 1, cz); if (neighbor) neighbor->isDirty = true; }
        if (lz == 0) { auto neighbor = GetChunk(cx, cy, cz - 1); if (neighbor) neighbor->isDirty = true; }
        if (lz == kChunkSizeZ - 1) { auto neighbor = GetChunk(cx, cy, cz + 1); if (neighbor) neighbor->isDirty = true; }
    }

    void VoxelWorld::GenerateProceduralWorld(int radiusX, int radiusZ, int heightChunks)
    {
        Clear();

        constexpr int kBaseHeight = 18;

        for (int cx = -radiusX; cx <= radiusX; ++cx)
        {
            for (int cz = -radiusZ; cz <= radiusZ; ++cz)
            {
                for (int cy = 0; cy < heightChunks; ++cy)
                {
                    auto chunk = GetOrCreateChunk(cx, cy, cz);
                    const int baseWorldX = cx * kChunkSizeX;
                    const int baseWorldY = cy * kChunkSizeY;
                    const int baseWorldZ = cz * kChunkSizeZ;

                    for (int lz = 0; lz < kChunkSizeZ; ++lz)
                    {
                        for (int lx = 0; lx < kChunkSizeX; ++lx)
                        {
                            const int wx = baseWorldX + lx;
                            const int wz = baseWorldZ + lz;
                            const int terrainHeight = kBaseHeight + static_cast<int>(ProceduralTerrainNoise(static_cast<float>(wx), static_cast<float>(wz)));

                            for (int ly = 0; ly < kChunkSizeY; ++ly)
                            {
                                const int wy = baseWorldY + ly;
                                BlockType block = BlockType::Air;

                                if (wy < terrainHeight - 4)
                                {
                                    block = BlockType::Stone;
                                }
                                else if (wy < terrainHeight)
                                {
                                    block = BlockType::Dirt;
                                }
                                else if (wy == terrainHeight)
                                {
                                    block = BlockType::Grass;
                                }

                                if (block != BlockType::Air)
                                {
                                    chunk->SetBlockLocal(lx, ly, lz, static_cast<std::uint8_t>(block));
                                }
                            }
                        }
                    }
                }
            }
        }

        // Add procedural trees on grass surfaces
        for (int cx = -radiusX; cx <= radiusX; ++cx)
        {
            for (int cz = -radiusZ; cz <= radiusZ; ++cz)
            {
                const int treeX = cx * kChunkSizeX + 8;
                const int treeZ = cz * kChunkSizeZ + 8;
                const int groundY = kBaseHeight + static_cast<int>(ProceduralTerrainNoise(static_cast<float>(treeX), static_cast<float>(treeZ)));

                if (groundY > 0 && ((cx * 17 + cz * 31) % 5 == 0))
                {
                    // Tree Trunk
                    for (int ty = 1; ty <= 5; ++ty)
                    {
                        SetBlock(treeX, groundY + ty, treeZ, BlockType::Wood);
                    }
                    // Tree Leaves crown
                    for (int dx = -2; dx <= 2; ++dx)
                    {
                        for (int dz = -2; dz <= 2; ++dz)
                        {
                            for (int dy = 4; dy <= 6; ++dy)
                            {
                                if (std::abs(dx) == 2 && std::abs(dz) == 2 && dy == 6) continue;
                                if (GetBlock(treeX + dx, groundY + dy, treeZ + dz) == static_cast<std::uint8_t>(BlockType::Air))
                                {
                                    SetBlock(treeX + dx, groundY + dy, treeZ + dz, BlockType::Leaves);
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    void VoxelWorld::GenerateChunkMesh(VoxelChunk& chunk)
    {
        chunk.cpuMesh.Clear();
        chunk.cpuCutoutMesh.Clear();

        const int startX = chunk.coord.x * kChunkSizeX;
        const int startY = chunk.coord.y * kChunkSizeY;
        const int startZ = chunk.coord.z * kChunkSizeZ;

        auto isSolidBlock = [this](int wx, int wy, int wz) -> bool
        {
            const std::uint8_t id = GetBlock(wx, wy, wz);
            return GetBlockProperties(static_cast<BlockType>(id)).isSolid;
        };

        auto isTransparentBlock = [this](int wx, int wy, int wz) -> bool
        {
            const std::uint8_t id = GetBlock(wx, wy, wz);
            return id == 0 || GetBlockProperties(static_cast<BlockType>(id)).isTransparent;
        };

        for (int lz = 0; lz < kChunkSizeZ; ++lz)
        {
            for (int ly = 0; ly < kChunkSizeY; ++ly)
            {
                for (int lx = 0; lx < kChunkSizeX; ++lx)
                {
                    const std::uint8_t blockId = chunk.GetBlockLocal(lx, ly, lz);
                    if (blockId == 0) continue;

                    const BlockType type = static_cast<BlockType>(blockId);
                    const BlockProperties& props = GetBlockProperties(type);
                    Rendering::ProceduralMeshData& targetMesh = props.isTransparent ? chunk.cpuCutoutMesh : chunk.cpuMesh;

                    const float px = static_cast<float>(startX + lx);
                    const float py = static_cast<float>(startY + ly);
                    const float pz = static_cast<float>(startZ + lz);

                    const int wx = startX + lx;
                    const int wy = startY + ly;
                    const int wz = startZ + lz;

                    // +Y Face (Top)
                    if (isTransparentBlock(wx, wy + 1, wz))
                    {
                        const float ao00 = ComputeVertexAO(isSolidBlock(wx - 1, wy + 1, wz), isSolidBlock(wx, wy + 1, wz - 1), isSolidBlock(wx - 1, wy + 1, wz - 1));
                        const float ao10 = ComputeVertexAO(isSolidBlock(wx + 1, wy + 1, wz), isSolidBlock(wx, wy + 1, wz - 1), isSolidBlock(wx + 1, wy + 1, wz - 1));
                        const float ao11 = ComputeVertexAO(isSolidBlock(wx + 1, wy + 1, wz), isSolidBlock(wx, wy + 1, wz + 1), isSolidBlock(wx + 1, wy + 1, wz + 1));
                        const float ao01 = ComputeVertexAO(isSolidBlock(wx - 1, wy + 1, wz), isSolidBlock(wx, wy + 1, wz + 1), isSolidBlock(wx - 1, wy + 1, wz + 1));

                        Rendering::ProceduralVertex v0{ { px, py + 1.0f, pz }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f }, { props.topColor[0], props.topColor[1], props.topColor[2], ao00 } };
                        Rendering::ProceduralVertex v1{ { px, py + 1.0f, pz + 1.0f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f }, { props.topColor[0], props.topColor[1], props.topColor[2], ao01 } };
                        Rendering::ProceduralVertex v2{ { px + 1.0f, py + 1.0f, pz + 1.0f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f }, { props.topColor[0], props.topColor[1], props.topColor[2], ao11 } };
                        Rendering::ProceduralVertex v3{ { px + 1.0f, py + 1.0f, pz }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f }, { props.topColor[0], props.topColor[1], props.topColor[2], ao10 } };
                        targetMesh.AddQuad(v0, v1, v2, v3);
                    }

                    // -Y Face (Bottom)
                    if (isTransparentBlock(wx, wy - 1, wz))
                    {
                        const float ao00 = ComputeVertexAO(isSolidBlock(wx - 1, wy - 1, wz), isSolidBlock(wx, wy - 1, wz - 1), isSolidBlock(wx - 1, wy - 1, wz - 1));
                        const float ao10 = ComputeVertexAO(isSolidBlock(wx + 1, wy - 1, wz), isSolidBlock(wx, wy - 1, wz - 1), isSolidBlock(wx + 1, wy - 1, wz - 1));
                        const float ao11 = ComputeVertexAO(isSolidBlock(wx + 1, wy - 1, wz), isSolidBlock(wx, wy - 1, wz + 1), isSolidBlock(wx + 1, wy - 1, wz + 1));
                        const float ao01 = ComputeVertexAO(isSolidBlock(wx - 1, wy - 1, wz), isSolidBlock(wx, wy - 1, wz + 1), isSolidBlock(wx - 1, wy - 1, wz + 1));

                        Rendering::ProceduralVertex v0{ { px, py, pz + 1.0f }, { 0.0f, -1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f }, { props.bottomColor[0], props.bottomColor[1], props.bottomColor[2], ao01 } };
                        Rendering::ProceduralVertex v1{ { px, py, pz }, { 0.0f, -1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f }, { props.bottomColor[0], props.bottomColor[1], props.bottomColor[2], ao00 } };
                        Rendering::ProceduralVertex v2{ { px + 1.0f, py, pz }, { 0.0f, -1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f }, { props.bottomColor[0], props.bottomColor[1], props.bottomColor[2], ao10 } };
                        Rendering::ProceduralVertex v3{ { px + 1.0f, py, pz + 1.0f }, { 0.0f, -1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f }, { props.bottomColor[0], props.bottomColor[1], props.bottomColor[2], ao11 } };
                        targetMesh.AddQuad(v0, v1, v2, v3);
                    }

                    // +Z Face (Front)
                    if (isTransparentBlock(wx, wy, wz + 1))
                    {
                        const float ao00 = ComputeVertexAO(isSolidBlock(wx - 1, wy, wz + 1), isSolidBlock(wx, wy - 1, wz + 1), isSolidBlock(wx - 1, wy - 1, wz + 1));
                        const float ao10 = ComputeVertexAO(isSolidBlock(wx + 1, wy, wz + 1), isSolidBlock(wx, wy - 1, wz + 1), isSolidBlock(wx + 1, wy - 1, wz + 1));
                        const float ao11 = ComputeVertexAO(isSolidBlock(wx + 1, wy, wz + 1), isSolidBlock(wx, wy + 1, wz + 1), isSolidBlock(wx + 1, wy + 1, wz + 1));
                        const float ao01 = ComputeVertexAO(isSolidBlock(wx - 1, wy, wz + 1), isSolidBlock(wx, wy + 1, wz + 1), isSolidBlock(wx - 1, wy + 1, wz + 1));

                        Rendering::ProceduralVertex v0{ { px, py, pz + 1.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao00 } };
                        Rendering::ProceduralVertex v1{ { px + 1.0f, py, pz + 1.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao10 } };
                        Rendering::ProceduralVertex v2{ { px + 1.0f, py + 1.0f, pz + 1.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao11 } };
                        Rendering::ProceduralVertex v3{ { px, py + 1.0f, pz + 1.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao01 } };
                        targetMesh.AddQuad(v0, v1, v2, v3);
                    }

                    // -Z Face (Back)
                    if (isTransparentBlock(wx, wy, wz - 1))
                    {
                        const float ao00 = ComputeVertexAO(isSolidBlock(wx + 1, wy, wz - 1), isSolidBlock(wx, wy - 1, wz - 1), isSolidBlock(wx + 1, wy - 1, wz - 1));
                        const float ao10 = ComputeVertexAO(isSolidBlock(wx - 1, wy, wz - 1), isSolidBlock(wx, wy - 1, wz - 1), isSolidBlock(wx - 1, wy - 1, wz - 1));
                        const float ao11 = ComputeVertexAO(isSolidBlock(wx - 1, wy, wz - 1), isSolidBlock(wx, wy + 1, wz - 1), isSolidBlock(wx - 1, wy + 1, wz - 1));
                        const float ao01 = ComputeVertexAO(isSolidBlock(wx + 1, wy, wz - 1), isSolidBlock(wx, wy + 1, wz - 1), isSolidBlock(wx + 1, wy + 1, wz - 1));

                        Rendering::ProceduralVertex v0{ { px + 1.0f, py, pz }, { 0.0f, 0.0f, -1.0f }, { -1.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao00 } };
                        Rendering::ProceduralVertex v1{ { px, py, pz }, { 0.0f, 0.0f, -1.0f }, { -1.0f, 0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao10 } };
                        Rendering::ProceduralVertex v2{ { px, py + 1.0f, pz }, { 0.0f, 0.0f, -1.0f }, { -1.0f, 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao11 } };
                        Rendering::ProceduralVertex v3{ { px + 1.0f, py + 1.0f, pz }, { 0.0f, 0.0f, -1.0f }, { -1.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao01 } };
                        targetMesh.AddQuad(v0, v1, v2, v3);
                    }

                    // +X Face (Right)
                    if (isTransparentBlock(wx + 1, wy, wz))
                    {
                        const float ao00 = ComputeVertexAO(isSolidBlock(wx + 1, wy, wz + 1), isSolidBlock(wx + 1, wy - 1, wz), isSolidBlock(wx + 1, wy - 1, wz + 1));
                        const float ao10 = ComputeVertexAO(isSolidBlock(wx + 1, wy, wz - 1), isSolidBlock(wx + 1, wy - 1, wz), isSolidBlock(wx + 1, wy - 1, wz - 1));
                        const float ao11 = ComputeVertexAO(isSolidBlock(wx + 1, wy, wz - 1), isSolidBlock(wx + 1, wy + 1, wz), isSolidBlock(wx + 1, wy + 1, wz - 1));
                        const float ao01 = ComputeVertexAO(isSolidBlock(wx + 1, wy, wz + 1), isSolidBlock(wx + 1, wy + 1, wz), isSolidBlock(wx + 1, wy + 1, wz + 1));

                        Rendering::ProceduralVertex v0{ { px + 1.0f, py, pz + 1.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -1.0f, 1.0f }, { 0.0f, 1.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao00 } };
                        Rendering::ProceduralVertex v1{ { px + 1.0f, py, pz }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -1.0f, 1.0f }, { 1.0f, 1.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao10 } };
                        Rendering::ProceduralVertex v2{ { px + 1.0f, py + 1.0f, pz }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -1.0f, 1.0f }, { 1.0f, 0.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao11 } };
                        Rendering::ProceduralVertex v3{ { px + 1.0f, py + 1.0f, pz + 1.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -1.0f, 1.0f }, { 0.0f, 0.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao01 } };
                        targetMesh.AddQuad(v0, v1, v2, v3);
                    }

                    // -X Face (Left)
                    if (isTransparentBlock(wx - 1, wy, wz))
                    {
                        const float ao00 = ComputeVertexAO(isSolidBlock(wx - 1, wy, wz - 1), isSolidBlock(wx - 1, wy - 1, wz), isSolidBlock(wx - 1, wy - 1, wz - 1));
                        const float ao10 = ComputeVertexAO(isSolidBlock(wx - 1, wy, wz + 1), isSolidBlock(wx - 1, wy - 1, wz), isSolidBlock(wx - 1, wy - 1, wz + 1));
                        const float ao11 = ComputeVertexAO(isSolidBlock(wx - 1, wy, wz + 1), isSolidBlock(wx - 1, wy + 1, wz), isSolidBlock(wx - 1, wy + 1, wz + 1));
                        const float ao01 = ComputeVertexAO(isSolidBlock(wx - 1, wy, wz - 1), isSolidBlock(wx - 1, wy + 1, wz), isSolidBlock(wx - 1, wy + 1, wz - 1));

                        Rendering::ProceduralVertex v0{ { px, py, pz }, { -1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f, 1.0f }, { 0.0f, 1.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao00 } };
                        Rendering::ProceduralVertex v1{ { px, py, pz + 1.0f }, { -1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f, 1.0f }, { 1.0f, 1.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao10 } };
                        Rendering::ProceduralVertex v2{ { px, py + 1.0f, pz + 1.0f }, { -1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f, 1.0f }, { 1.0f, 0.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao11 } };
                        Rendering::ProceduralVertex v3{ { px, py + 1.0f, pz }, { -1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f, 1.0f }, { 0.0f, 0.0f }, { props.sideColor[0], props.sideColor[1], props.sideColor[2], ao01 } };
                        targetMesh.AddQuad(v0, v1, v2, v3);
                    }
                }
            }
        }

        chunk.cpuMesh.CalculateBounds();
        chunk.cpuCutoutMesh.CalculateBounds();
        chunk.hasCpuMeshReady = true;
        chunk.isDirty = false;
        chunk.isMeshing = false;
    }

    void VoxelWorld::UpdateMeshes(
        Neo::Core::JobSystem* jobSystem,
        ID3D12Device* device,
        ID3D12GraphicsCommandList* commandList,
        std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>* outStagingGarbage)
    {
        std::vector<std::shared_ptr<VoxelChunk>> dirtyChunks;
        {
            std::lock_guard<std::mutex> lock(chunksMutex_);
            for (auto& pair : chunks_)
            {
                if (pair.second->isDirty && !pair.second->isMeshing)
                {
                    pair.second->isMeshing = true;
                    dirtyChunks.push_back(pair.second);
                }
            }
        }

        if (dirtyChunks.empty() && chunks_.empty())
        {
            return;
        }

        // Execute multithreaded meshing via JobSystem::ParallelFor
        if (!dirtyChunks.empty())
        {
            if (jobSystem != nullptr && jobSystem->WorkerCount() > 0)
            {
                jobSystem->ParallelFor(0, dirtyChunks.size(), 4, [this, &dirtyChunks](std::size_t index)
                {
                    GenerateChunkMesh(*dirtyChunks[index]);
                });
            }
            else
            {
                for (auto& chunk : dirtyChunks)
                {
                    GenerateChunkMesh(*chunk);
                }
            }
        }

        // Upload any ready CPU meshes to GPU buffers
        if (device != nullptr && commandList != nullptr)
        {
            std::lock_guard<std::mutex> lock(chunksMutex_);
            for (auto& pair : chunks_)
            {
                auto& chunk = *pair.second;
                if (chunk.hasCpuMeshReady)
                {
                    if (!chunk.cpuMesh.vertices.empty())
                    {
                        chunk.gpuOpaqueMesh.Update(
                            device,
                            commandList,
                            chunk.cpuMesh.vertices.data(),
                            chunk.cpuMesh.vertices.size() * sizeof(Rendering::ProceduralVertex),
                            sizeof(Rendering::ProceduralVertex),
                            chunk.cpuMesh.indices.data(),
                            chunk.cpuMesh.indices.size(),
                            outStagingGarbage);
                        chunk.gpuOpaqueMesh.SetBounds(chunk.cpuMesh.bounds);
                    }
                    else
                    {
                        chunk.gpuOpaqueMesh.Release();
                    }

                    if (!chunk.cpuCutoutMesh.vertices.empty())
                    {
                        chunk.gpuCutoutMesh.Update(
                            device,
                            commandList,
                            chunk.cpuCutoutMesh.vertices.data(),
                            chunk.cpuCutoutMesh.vertices.size() * sizeof(Rendering::ProceduralVertex),
                            sizeof(Rendering::ProceduralVertex),
                            chunk.cpuCutoutMesh.indices.data(),
                            chunk.cpuCutoutMesh.indices.size(),
                            outStagingGarbage);
                        chunk.gpuCutoutMesh.SetBounds(chunk.cpuCutoutMesh.bounds);
                    }
                    else
                    {
                        chunk.gpuCutoutMesh.Release();
                    }

                    chunk.hasGpuMesh = true;
                    chunk.hasCpuMeshReady = false;
                }
            }
        }
    }

    VoxelRaycastHit VoxelWorld::Raycast(const std::array<float, 3>& origin, const std::array<float, 3>& direction, float maxDistance) const
    {
        return RaycastVoxelGrid(origin, direction, maxDistance, [this](int x, int y, int z) -> std::uint8_t
        {
            return GetBlock(x, y, z);
        });
    }

    bool VoxelWorld::BreakBlock(const VoxelRaycastHit& hit)
    {
        if (!hit.hit || hit.blockType == 0)
        {
            return false;
        }

        SetBlock(hit.blockX, hit.blockY, hit.blockZ, BlockType::Air);
        return true;
    }

    bool VoxelWorld::PlaceBlock(const VoxelRaycastHit& hit, BlockType block)
    {
        if (!hit.hit || block == BlockType::Air)
        {
            return false;
        }

        const auto pos = hit.PlacementPosition();
        SetBlock(pos[0], pos[1], pos[2], block);
        return true;
    }
}
