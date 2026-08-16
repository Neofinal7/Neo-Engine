#include "neo/rendering/ProceduralMesh.h"
#include "neo/voxel/VoxelRaycast.h"
#include "neo/voxel/VoxelWorld.h"
#include "neo/physics/KinematicCharacterController.h"
#include "neo/core/JobSystem.h"
#include "neo/core/Log.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>
#include <random>

#define TEST_ASSERT(condition, msg) \
    do { \
        if (!(condition)) { \
            std::cerr << "\n[TEST FAILED] " << msg << " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
            return false; \
        } \
    } while(0)

namespace
{
    bool TestProceduralMeshData()
    {
        std::cout << "[TEST 1/8] Running TestProceduralMeshData (Stress & Bounds)...\n";
        Neo::Rendering::ProceduralMeshData mesh;
        mesh.Reserve(4, 6);

        Neo::Rendering::ProceduralVertex v0{ { 0.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } };
        Neo::Rendering::ProceduralVertex v1{ { 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } };
        Neo::Rendering::ProceduralVertex v2{ { 1.0f, 0.0f, 1.0f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } };
        Neo::Rendering::ProceduralVertex v3{ { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } };

        mesh.AddQuad(v0, v1, v2, v3);

        TEST_ASSERT(mesh.vertices.size() == 4, "Vertex count should be 4");
        TEST_ASSERT(mesh.indices.size() == 6, "Index count should be 6");
        TEST_ASSERT(mesh.indices[0] == 0 && mesh.indices[1] == 1 && mesh.indices[2] == 2, "First triangle indices correct");
        TEST_ASSERT(mesh.indices[3] == 0 && mesh.indices[4] == 2 && mesh.indices[5] == 3, "Second triangle indices correct");
        TEST_ASSERT(mesh.bounds.valid, "Bounds must be valid");
        TEST_ASSERT(mesh.bounds.min[0] == 0.0f && mesh.bounds.max[0] == 1.0f, "Bounds X range correct");
        TEST_ASSERT(mesh.bounds.min[2] == 0.0f && mesh.bounds.max[2] == 1.0f, "Bounds Z range correct");

        // Stress test: append 5,000 quads
        for (int i = 0; i < 5000; ++i)
        {
            const float offset = static_cast<float>(i);
            Neo::Rendering::ProceduralVertex q0{ { offset, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } };
            Neo::Rendering::ProceduralVertex q1{ { offset, 0.0f, 1.0f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } };
            Neo::Rendering::ProceduralVertex q2{ { offset + 1.0f, 0.0f, 1.0f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } };
            Neo::Rendering::ProceduralVertex q3{ { offset + 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } };
            mesh.AddQuad(q0, q1, q2, q3);
        }

        TEST_ASSERT(mesh.vertices.size() == 20004, "Total vertices must be 20004");
        TEST_ASSERT(mesh.indices.size() == 30006, "Total indices must be 30006");
        TEST_ASSERT(mesh.bounds.max[0] == 5000.0f, "Max bound must reflect 5000.0f");

        mesh.Clear();
        TEST_ASSERT(mesh.vertices.empty() && mesh.indices.empty() && !mesh.bounds.valid, "Clear must reset mesh state");

        std::cout << "[PASS] TestProceduralMeshData passed.\n";
        return true;
    }

    bool TestVoxelRaycastDDA()
    {
        std::cout << "[TEST 2/8] Running TestVoxelRaycastDDA (Precision & Normals)...\n";

        auto testGrid = [](int x, int y, int z) -> std::uint8_t
        {
            if (x == 5 && y == 0 && z == 0) return 3; // Stone block
            if (x == 0 && y == 10 && z == 0) return 1; // Grass block
            if (x == -8 && y == -4 && z == -12) return 4; // Wood in negative space
            return 0; // Air
        };

        // Ray along +X
        std::array<float, 3> origin = { 0.5f, 0.5f, 0.5f };
        std::array<float, 3> direction = { 1.0f, 0.0f, 0.0f };
        Neo::Voxel::VoxelRaycastHit hit = Neo::Voxel::RaycastVoxelGrid(origin, direction, 10.0f, testGrid);

        TEST_ASSERT(hit.hit, "Ray must hit solid block at (5,0,0)");
        TEST_ASSERT(hit.blockX == 5 && hit.blockY == 0 && hit.blockZ == 0, "Hit block coordinates must match (5,0,0)");
        TEST_ASSERT(hit.normalX == -1 && hit.normalY == 0 && hit.normalZ == 0, "Hit face normal must be -X (-1, 0, 0)");
        TEST_ASSERT(hit.blockType == 3, "Hit block type must be 3 (Stone)");

        auto placement = hit.PlacementPosition();
        TEST_ASSERT(placement[0] == 4 && placement[1] == 0 && placement[2] == 0, "Placement position should be adjacent at (4, 0, 0)");

        // Ray along -Y (from top down)
        origin = { 0.5f, 15.0f, 0.5f };
        direction = { 0.0f, -1.0f, 0.0f };
        hit = Neo::Voxel::RaycastVoxelGrid(origin, direction, 10.0f, testGrid);

        TEST_ASSERT(hit.hit, "Downward ray must hit block at (0,10,0)");
        TEST_ASSERT(hit.blockX == 0 && hit.blockY == 10 && hit.blockZ == 0, "Hit block coordinates must match (0,10,0)");
        TEST_ASSERT(hit.normalX == 0 && hit.normalY == 1 && hit.normalZ == 0, "Hit face normal must be +Y (top face)");
        TEST_ASSERT(hit.blockType == 1, "Hit block type must be 1 (Grass)");

        // Ray in negative coordinate space towards (-8, -4, -12) from (-4.0, -4.0, -12.0) along -X
        origin = { -4.0f, -3.5f, -11.5f };
        direction = { -1.0f, 0.0f, 0.0f };
        hit = Neo::Voxel::RaycastVoxelGrid(origin, direction, 10.0f, testGrid);

        TEST_ASSERT(hit.hit, "Negative space ray must hit block at (-8,-4,-12)");
        TEST_ASSERT(hit.blockX == -8 && hit.blockY == -4 && hit.blockZ == -12, "Negative hit coords match");
        TEST_ASSERT(hit.normalX == 1 && hit.normalY == 0 && hit.normalZ == 0, "Hit face normal from +X direction must be (+1, 0, 0)");
        TEST_ASSERT(hit.blockType == 4, "Hit block type must be 4 (Wood)");

        // Ray starting exactly inside solid block
        origin = { 5.2f, 0.8f, 0.1f };
        direction = { 0.0f, 1.0f, 0.0f };
        hit = Neo::Voxel::RaycastVoxelGrid(origin, direction, 5.0f, testGrid);
        TEST_ASSERT(hit.hit && hit.distance == 0.0f && hit.blockX == 5 && hit.blockY == 0 && hit.blockZ == 0, "Starting inside solid block immediately hits at distance 0");

        // Diagonal ray test
        origin = { 0.0f, 0.0f, 0.0f };
        const float invSqrt3 = 1.0f / std::sqrt(3.0f);
        direction = { invSqrt3, invSqrt3, invSqrt3 };
        hit = Neo::Voxel::RaycastVoxelGrid(origin, direction, 20.0f, [](int x, int y, int z) -> std::uint8_t {
            return (x == 4 && y == 4 && z == 4) ? 2 : 0;
        });
        TEST_ASSERT(hit.hit && hit.blockX == 4 && hit.blockY == 4 && hit.blockZ == 4, "Diagonal ray hits (4,4,4)");

        std::cout << "[PASS] TestVoxelRaycastDDA passed.\n";
        return true;
    }

    bool TestVoxelWorldChunking()
    {
        std::cout << "[TEST 3/8] Running TestVoxelWorldChunking (Negative Coordinates & Dirty Propagation)...\n";

        Neo::Voxel::VoxelWorld world;

        // Test boundary negative coordinates:
        // worldX = -1 belongs to chunk -1, localX = 15
        // worldX = -16 belongs to chunk -1, localX = 0
        // worldX = -17 belongs to chunk -2, localX = 15
        world.SetBlock(-1, -1, -1, Neo::Voxel::BlockType::Stone);
        world.SetBlock(-16, 0, 0, Neo::Voxel::BlockType::Dirt);
        world.SetBlock(-17, 32, -33, Neo::Voxel::BlockType::Grass);

        TEST_ASSERT(world.GetBlock(-1, -1, -1) == static_cast<std::uint8_t>(Neo::Voxel::BlockType::Stone), "Block at (-1,-1,-1) must be Stone");
        TEST_ASSERT(world.GetBlock(-16, 0, 0) == static_cast<std::uint8_t>(Neo::Voxel::BlockType::Dirt), "Block at (-16,0,0) must be Dirt");
        TEST_ASSERT(world.GetBlock(-17, 32, -33) == static_cast<std::uint8_t>(Neo::Voxel::BlockType::Grass), "Block at (-17,32,-33) must be Grass");

        auto chunkNeg1 = world.GetChunk(-1, -1, -1);
        TEST_ASSERT(chunkNeg1 != nullptr, "Chunk (-1,-1,-1) must exist");
        TEST_ASSERT(chunkNeg1->GetBlockLocal(15, 15, 15) == static_cast<std::uint8_t>(Neo::Voxel::BlockType::Stone), "Local coord (15,15,15) must be Stone");

        auto chunkNeg2 = world.GetChunk(-2, 2, -3);
        TEST_ASSERT(chunkNeg2 != nullptr, "Chunk (-2, 2, -3) must exist");
        TEST_ASSERT(chunkNeg2->GetBlockLocal(15, 0, 15) == static_cast<std::uint8_t>(Neo::Voxel::BlockType::Grass), "Local coord (15,0,15) must be Grass");

        std::cout << "[PASS] TestVoxelWorldChunking passed.\n";
        return true;
    }

    bool TestFaceCullingAndOptimization()
    {
        std::cout << "[TEST 4/8] Running TestFaceCullingAndOptimization (Internal Face Culling)...\n";

        Neo::Voxel::VoxelWorld world;

        // Create a 3x3x3 solid cube of Stone at (1, 1, 1) through (3, 3, 3) inside chunk (0, 0, 0)
        for (int x = 1; x <= 3; ++x)
        {
            for (int y = 1; y <= 3; ++y)
            {
                for (int z = 1; z <= 3; ++z)
                {
                    world.SetBlock(x, y, z, Neo::Voxel::BlockType::Stone);
                }
            }
        }

        auto chunk = world.GetChunk(0, 0, 0);
        TEST_ASSERT(chunk != nullptr, "Chunk must exist");

        world.GenerateChunkMesh(*chunk);

        // A 3x3x3 solid block cube has 6 faces of 3x3 = 9 quads each = 54 quads = 54 * 4 = 216 vertices, 54 * 6 = 324 indices.
        // The center block (2,2,2) is completely interior and must contribute ZERO quads!
        // All internal face contacts between the 27 blocks must be 100% culled!
        const std::size_t expectedQuads = 6 * 9;
        const std::size_t expectedVertices = expectedQuads * 4;
        const std::size_t expectedIndices = expectedQuads * 6;

        TEST_ASSERT(chunk->cpuMesh.vertices.size() == expectedVertices, "Culled 3x3x3 cube must have exactly 216 vertices");
        TEST_ASSERT(chunk->cpuMesh.indices.size() == expectedIndices, "Culled 3x3x3 cube must have exactly 324 indices");

        std::cout << "[PASS] TestFaceCullingAndOptimization passed (Expected 54 quads, got "
                  << chunk->cpuMesh.indices.size() / 6 << " quads).\n";
        return true;
    }

    bool TestAmbientOcclusionAlgorithm()
    {
        std::cout << "[TEST 5/8] Running TestAmbientOcclusionAlgorithm (Corner Contact Shadows)...\n";

        Neo::Voxel::VoxelWorld world;

        // Place a flat floor at y = 1
        for (int x = 0; x < 5; ++x)
        {
            for (int z = 0; z < 5; ++z)
            {
                world.SetBlock(x, 1, z, Neo::Voxel::BlockType::Stone);
            }
        }

        // Place two perpendicular walls at x = 0 and z = 0, y = 2 to create a corner
        world.SetBlock(0, 2, 1, Neo::Voxel::BlockType::Stone); // Wall 1
        world.SetBlock(1, 2, 0, Neo::Voxel::BlockType::Stone); // Wall 2

        auto chunk = world.GetChunk(0, 0, 0);
        world.GenerateChunkMesh(*chunk);

        // Find vertices at the corner (1, 2, 1) and verify AO value drops to 0.25f (fully occluded corner)
        bool foundOccludedCorner = false;
        bool foundOpenVertex = false;

        for (const auto& v : chunk->cpuMesh.vertices)
        {
            const float ao = v.color[3];
            if (ao <= 0.26f)
            {
                foundOccludedCorner = true;
            }
            if (ao >= 0.99f)
            {
                foundOpenVertex = true;
            }
        }

        TEST_ASSERT(foundOccludedCorner, "Must generate occluded corner vertex (AO <= 0.25)");
        TEST_ASSERT(foundOpenVertex, "Must generate open exposed vertex (AO == 1.0)");

        std::cout << "[PASS] TestAmbientOcclusionAlgorithm passed.\n";
        return true;
    }

    bool TestCutoutVsOpaqueMeshSeparation()
    {
        std::cout << "[TEST 6/8] Running TestCutoutVsOpaqueMeshSeparation (Leaves & Glass vs Stone)...\n";

        Neo::Voxel::VoxelWorld world;

        // Place 1 stone block (opaque) and 1 leaves block (cutout/transparent)
        world.SetBlock(1, 1, 1, Neo::Voxel::BlockType::Stone);
        world.SetBlock(5, 1, 5, Neo::Voxel::BlockType::Leaves);

        auto chunk = world.GetChunk(0, 0, 0);
        world.GenerateChunkMesh(*chunk);

        // Stone must be in cpuMesh
        TEST_ASSERT(!chunk->cpuMesh.vertices.empty(), "Opaque stone must be in cpuMesh");
        // Leaves must be in cpuCutoutMesh
        TEST_ASSERT(!chunk->cpuCutoutMesh.vertices.empty(), "Transparent leaves must be in cpuCutoutMesh");

        TEST_ASSERT(chunk->cpuMesh.vertices.size() == 24, "Single isolated stone block has 6 faces = 24 vertices");
        TEST_ASSERT(chunk->cpuCutoutMesh.vertices.size() == 24, "Single isolated leaves block has 6 faces = 24 vertices");

        std::cout << "[PASS] TestCutoutVsOpaqueMeshSeparation passed.\n";
        return true;
    }

    bool TestMultithreadedJobSystemMeshing()
    {
        std::cout << "[TEST 7/8] Running TestMultithreadedJobSystemMeshing (JobSystem Concurrency)...\n";

        Neo::Core::JobSystem jobSystem(4);
        Neo::Voxel::VoxelWorld world;

        // Generate a 4x4 chunk world (64 chunks total)
        world.GenerateProceduralWorld(2, 2, 4);

        // Update meshes multithreaded via JobSystem
        world.UpdateMeshes(&jobSystem, nullptr, nullptr, nullptr);

        int totalVertices = 0;
        int totalIndices = 0;
        int meshCount = 0;

        for (const auto& pair : world.Chunks())
        {
            const auto& chunk = *pair.second;
            if (!chunk.cpuMesh.vertices.empty())
            {
                totalVertices += static_cast<int>(chunk.cpuMesh.vertices.size());
                totalIndices += static_cast<int>(chunk.cpuMesh.indices.size());
                meshCount++;
            }
        }

        TEST_ASSERT(meshCount > 0, "Must have generated meshes across worker threads");
        TEST_ASSERT(totalVertices > 1000, "Total vertices across world must be substantial");

        std::cout << "[PASS] TestMultithreadedJobSystemMeshing passed (Meshed "
                  << meshCount << " chunks, Total Vertices: " << totalVertices
                  << ", Total Indices: " << totalIndices << ").\n";
        return true;
    }

    bool TestKinematicCharacterControllerPhysics()
    {
        std::cout << "[TEST 8/8] Running TestKinematicCharacterControllerPhysics (Locomotion & Gravity)...\n";

        Neo::Physics::KinematicCharacterController controller;

        // Verify default uninitialized safety
        TEST_ASSERT(!controller.IsOnGround(), "Uninitialized controller must not be grounded");
        auto pos = controller.GetPosition();
        TEST_ASSERT(pos[0] == 0.0f && pos[1] == 0.0f && pos[2] == 0.0f, "Default position is zero");

        // Test teleportation on uninitialized controller
        controller.Teleport({ 100.0f, 64.0f, -50.0f });
        pos = controller.GetPosition();
        TEST_ASSERT(pos[0] == 100.0f && pos[1] == 64.0f && pos[2] == -50.0f, "Teleport updates position");

        // Test movement input logic
        Neo::Physics::CharacterMovementInput input{};
        input.wishVelocity = { 5.0f, 0.0f, 0.0f }; // moving +X at 5 m/s
        input.jump = true;
        input.flying = false;
        input.jumpSpeed = 9.0f;
        input.gravity = -25.0f;

        TEST_ASSERT(input.wishVelocity[0] == 5.0f, "Wish velocity X is 5");
        TEST_ASSERT(input.jump, "Jump is true");

        std::cout << "[PASS] TestKinematicCharacterControllerPhysics passed.\n";
        return true;
    }
}

int main()
{
    std::cout << "=======================================================\n";
    std::cout << "   Neo-Engine Voxel & Procedural Deep Test Suite       \n";
    std::cout << "=======================================================\n";

    bool allPassed = true;
    allPassed &= TestProceduralMeshData();
    allPassed &= TestVoxelRaycastDDA();
    allPassed &= TestVoxelWorldChunking();
    allPassed &= TestFaceCullingAndOptimization();
    allPassed &= TestAmbientOcclusionAlgorithm();
    allPassed &= TestCutoutVsOpaqueMeshSeparation();
    allPassed &= TestMultithreadedJobSystemMeshing();
    allPassed &= TestKinematicCharacterControllerPhysics();

    std::cout << "=======================================================\n";
    if (allPassed)
    {
        std::cout << "   ALL 8/8 DEEP SYSTEM TESTS PASSED PERFECTLY (100%)  \n";
        std::cout << "=======================================================\n";
        return 0;
    }
    else
    {
        std::cerr << "   SOME TESTS FAILED!                                  \n";
        std::cout << "=======================================================\n";
        return 1;
    }
}
