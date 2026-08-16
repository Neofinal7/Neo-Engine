#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>

namespace Neo::Voxel
{
    struct VoxelRaycastHit
    {
        bool hit = false;
        int blockX = 0;
        int blockY = 0;
        int blockZ = 0;
        int normalX = 0;
        int normalY = 0;
        int normalZ = 0;
        float distance = 0.0f;
        std::uint8_t blockType = 0;

        // Position where a new block would be placed (adjacent to the hit face)
        std::array<int, 3> PlacementPosition() const noexcept
        {
            return { blockX + normalX, blockY + normalY, blockZ + normalZ };
        }
    };

    /**
     * @brief Fast 3D Digital Differential Analyzer (DDA / Amanatides-Woo) voxel grid raycasting.
     * Traverses integer grid cells along a continuous 3D ray with O(1) step complexity.
     * 
     * @param origin Ray start position (world space)
     * @param direction Ray direction vector (should be normalized)
     * @param maxDistance Maximum distance to traverse
     * @param isSolidFn Callback returning block ID or 0 if air/non-solid: uint8_t(int x, int y, int z)
     */
    inline VoxelRaycastHit RaycastVoxelGrid(
        const std::array<float, 3>& origin,
        const std::array<float, 3>& direction,
        float maxDistance,
        const std::function<std::uint8_t(int x, int y, int z)>& isSolidFn)
    {
        VoxelRaycastHit result{};
        if (!isSolidFn || maxDistance <= 0.0f)
        {
            return result;
        }

        const float dirX = direction[0];
        const float dirY = direction[1];
        const float dirZ = direction[2];

        // Starting voxel coordinates
        int x = static_cast<int>(std::floor(origin[0]));
        int y = static_cast<int>(std::floor(origin[1]));
        int z = static_cast<int>(std::floor(origin[2]));

        // Check if starting inside a solid block
        const std::uint8_t startBlock = isSolidFn(x, y, z);
        if (startBlock != 0)
        {
            result.hit = true;
            result.blockX = x;
            result.blockY = y;
            result.blockZ = z;
            result.normalX = 0;
            result.normalY = 0;
            result.normalZ = 0;
            result.distance = 0.0f;
            result.blockType = startBlock;
            return result;
        }

        const int stepX = (dirX > 0.0f) ? 1 : ((dirX < 0.0f) ? -1 : 0);
        const int stepY = (dirY > 0.0f) ? 1 : ((dirY < 0.0f) ? -1 : 0);
        const int stepZ = (dirZ > 0.0f) ? 1 : ((dirZ < 0.0f) ? -1 : 0);

        constexpr float kInfinity = 1e30f;
        const float tDeltaX = (std::abs(dirX) > 1e-6f) ? std::abs(1.0f / dirX) : kInfinity;
        const float tDeltaY = (std::abs(dirY) > 1e-6f) ? std::abs(1.0f / dirY) : kInfinity;
        const float tDeltaZ = (std::abs(dirZ) > 1e-6f) ? std::abs(1.0f / dirZ) : kInfinity;

        float tMaxX = (stepX > 0) ? (static_cast<float>(x + 1) - origin[0]) * tDeltaX : (origin[0] - static_cast<float>(x)) * tDeltaX;
        float tMaxY = (stepY > 0) ? (static_cast<float>(y + 1) - origin[1]) * tDeltaY : (origin[1] - static_cast<float>(y)) * tDeltaY;
        float tMaxZ = (stepZ > 0) ? (static_cast<float>(z + 1) - origin[2]) * tDeltaZ : (origin[2] - static_cast<float>(z)) * tDeltaZ;

        int normalX = 0;
        int normalY = 0;
        int normalZ = 0;
        float currentDistance = 0.0f;

        while (currentDistance <= maxDistance)
        {
            if (tMaxX < tMaxY)
            {
                if (tMaxX < tMaxZ)
                {
                    x += stepX;
                    currentDistance = tMaxX;
                    tMaxX += tDeltaX;
                    normalX = -stepX;
                    normalY = 0;
                    normalZ = 0;
                }
                else
                {
                    z += stepZ;
                    currentDistance = tMaxZ;
                    tMaxZ += tDeltaZ;
                    normalX = 0;
                    normalY = 0;
                    normalZ = -stepZ;
                }
            }
            else
            {
                if (tMaxY < tMaxZ)
                {
                    y += stepY;
                    currentDistance = tMaxY;
                    tMaxY += tDeltaY;
                    normalX = 0;
                    normalY = -stepY;
                    normalZ = 0;
                }
                else
                {
                    z += stepZ;
                    currentDistance = tMaxZ;
                    tMaxZ += tDeltaZ;
                    normalX = 0;
                    normalY = 0;
                    normalZ = -stepZ;
                }
            }

            if (currentDistance > maxDistance)
            {
                break;
            }

            const std::uint8_t block = isSolidFn(x, y, z);
            if (block != 0)
            {
                result.hit = true;
                result.blockX = x;
                result.blockY = y;
                result.blockZ = z;
                result.normalX = normalX;
                result.normalY = normalY;
                result.normalZ = normalZ;
                result.distance = currentDistance;
                result.blockType = block;
                return result;
            }
        }

        return result;
    }
}
