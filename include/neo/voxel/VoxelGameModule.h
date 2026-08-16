#pragma once

#include "neo/gameplay/IGameModule.h"
#include "neo/physics/KinematicCharacterController.h"
#include "neo/voxel/VoxelWorld.h"

#include <memory>

namespace JPH
{
    class PhysicsSystem;
    class TempAllocator;
}

namespace Neo::Core
{
    class JobSystem;
}

namespace Neo::Voxel
{
    class VoxelGameModule : public Gameplay::IGameModule
    {
    public:
        VoxelGameModule();
        ~VoxelGameModule() override;

        bool Initialize(
            JPH::PhysicsSystem* physicsSystem,
            JPH::TempAllocator* tempAllocator,
            Neo::Core::JobSystem* jobSystem,
            const std::array<float, 3>& playerSpawnPos = { 8.0f, 32.0f, 8.0f });

        bool OnInit() override;
        void OnShutdown() override;
        void OnUpdate(float deltaTime, const Gameplay::GameInputState& input) override;
        void OnPhysicsUpdate(float fixedDeltaTime) override;
        void OnRender() override;

        VoxelWorld& World() noexcept { return world_; }
        const VoxelWorld& World() const noexcept { return world_; }

        Physics::KinematicCharacterController& PlayerController() noexcept { return playerController_; }
        const Physics::KinematicCharacterController& PlayerController() const noexcept { return playerController_; }

        const VoxelRaycastHit& CrosshairHit() const noexcept { return crosshairHit_; }
        BlockType ActiveBlockType() const noexcept { return activeBlockType_; }
        void SetActiveBlockType(BlockType type) noexcept { activeBlockType_ = type; }

        void PerformPrimaryAction();   // Break targeted block
        void PerformSecondaryAction(); // Place active block

        void RenderVoxelMeshes(
            ID3D12Device* device,
            ID3D12GraphicsCommandList* commandList,
            std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>* outStagingGarbage);

    private:
        VoxelWorld world_{};
        Physics::KinematicCharacterController playerController_{};
        Neo::Core::JobSystem* jobSystem_ = nullptr;
        VoxelRaycastHit crosshairHit_{};
        BlockType activeBlockType_ = BlockType::Stone;
        std::array<float, 3> cameraForward_{ 0.0f, 0.0f, 1.0f };
        bool initialized_ = false;
    };
}
