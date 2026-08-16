#include "neo/voxel/VoxelGameModule.h"
#include "neo/core/Log.h"

#include <cmath>

namespace Neo::Voxel
{
    VoxelGameModule::VoxelGameModule() = default;
    VoxelGameModule::~VoxelGameModule() = default;

    bool VoxelGameModule::Initialize(
        JPH::PhysicsSystem* physicsSystem,
        JPH::TempAllocator* tempAllocator,
        Neo::Core::JobSystem* jobSystem,
        const std::array<float, 3>& playerSpawnPos)
    {
        jobSystem_ = jobSystem;

        // Initialize Procedural Voxel World
        world_.GenerateProceduralWorld(4, 4, 4);

        // Initialize Player Kinematic Character Controller
        Physics::CharacterSettings settings{};
        settings.radius = 0.35f;
        settings.halfHeight = 0.65f;
        settings.stepUpHeight = 0.6f;
        settings.stepDownExtra = 0.5f;

        if (physicsSystem != nullptr && tempAllocator != nullptr)
        {
            playerController_.Initialize(physicsSystem, tempAllocator, playerSpawnPos, settings);
        }

        activeBlockType_ = BlockType::Stone;
        initialized_ = true;

        NEO_LOG_INFO("VoxelGame", "VoxelGameModule initialized successfully.");
        return true;
    }

    bool VoxelGameModule::OnInit()
    {
        return initialized_;
    }

    void VoxelGameModule::OnShutdown()
    {
        world_.Clear();
        initialized_ = false;
    }

    void VoxelGameModule::OnUpdate(float deltaTime, const Gameplay::GameInputState& input)
    {
        if (!initialized_)
        {
            return;
        }

        (void)deltaTime;

        // Update active slot block selection (1-9)
        static const BlockType sSlotMapping[] =
        {
            BlockType::Grass,
            BlockType::Dirt,
            BlockType::Stone,
            BlockType::Wood,
            BlockType::Leaves,
            BlockType::Glass,
            BlockType::Sand,
            BlockType::Flower
        };

        if (input.selectedSlot >= 1 && input.selectedSlot <= 8)
        {
            activeBlockType_ = sSlotMapping[input.selectedSlot - 1];
        }

        // Perform raycast from player camera
        const auto playerPos = playerController_.GetPosition();
        const std::array<float, 3> eyePos = { playerPos[0], playerPos[1] + 1.62f, playerPos[2] };

        crosshairHit_ = world_.Raycast(eyePos, cameraForward_, 6.0f);

        if (input.primaryAction)
        {
            PerformPrimaryAction();
        }
        else if (input.secondaryAction)
        {
            PerformSecondaryAction();
        }
    }

    void VoxelGameModule::OnPhysicsUpdate(float fixedDeltaTime)
    {
        (void)fixedDeltaTime;
    }

    void VoxelGameModule::OnRender()
    {
    }

    void VoxelGameModule::PerformPrimaryAction()
    {
        if (crosshairHit_.hit)
        {
            world_.BreakBlock(crosshairHit_);
        }
    }

    void VoxelGameModule::PerformSecondaryAction()
    {
        if (crosshairHit_.hit && activeBlockType_ != BlockType::Air)
        {
            world_.PlaceBlock(crosshairHit_, activeBlockType_);
        }
    }

    void VoxelGameModule::RenderVoxelMeshes(
        ID3D12Device* device,
        ID3D12GraphicsCommandList* commandList,
        std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>* outStagingGarbage)
    {
        world_.UpdateMeshes(jobSystem_, device, commandList, outStagingGarbage);
    }
}
