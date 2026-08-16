#include "neo/physics/KinematicCharacterController.h"
#include "neo/core/Log.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Core/TempAllocator.h>

#include <algorithm>
#include <cmath>

namespace Neo::Physics
{
    namespace
    {
        class CharacterObjectLayerFilter : public JPH::ObjectLayerFilter
        {
        public:
            bool ShouldCollide(JPH::ObjectLayer inLayer) const override
            {
                // Collide with both non-moving (terrain/static objects) and moving (dynamic bodies)
                return inLayer != 2; // PhysicsLayers::NO_COLLISION
            }
        };

        class CharacterBroadPhaseLayerFilter : public JPH::BroadPhaseLayerFilter
        {
        public:
            bool ShouldCollide(JPH::BroadPhaseLayer inLayer) const override
            {
                (void)inLayer;
                return true;
            }
        };

        const CharacterObjectLayerFilter sObjectFilter{};
        const CharacterBroadPhaseLayerFilter sBroadPhaseFilter{};
        const JPH::BodyFilter sBodyFilter{};
        const JPH::ShapeFilter sShapeFilter{};
    }

    KinematicCharacterController::KinematicCharacterController() = default;
    KinematicCharacterController::~KinematicCharacterController() = default;

    bool KinematicCharacterController::Initialize(
        JPH::PhysicsSystem* physicsSystem,
        JPH::TempAllocator* tempAllocator,
        const std::array<float, 3>& startPosition,
        const CharacterSettings& settings)
    {
        if (physicsSystem == nullptr || tempAllocator == nullptr)
        {
            NEO_LOG_ERROR("CharacterController", "Cannot initialize character controller with null physics system or temp allocator.");
            return false;
        }

        physicsSystem_ = physicsSystem;
        tempAllocator_ = tempAllocator;
        settings_ = settings;

        // Create upright capsule shape (standing along Y axis)
        JPH::Ref<JPH::Shape> capsuleShape = new JPH::CapsuleShape(settings.halfHeight, settings.radius);

        JPH::CharacterVirtualSettings characterSettings{};
        characterSettings.mShape = capsuleShape;
        characterSettings.mMaxSlopeAngle = settings.maxSlopeAngleDegrees * (3.14159265f / 180.0f);
        characterSettings.mMass = settings.mass;
        characterSettings.mMaxNumHits = 256;
        characterSettings.mHitReductionCosMaxAngle = 0.999f;
        characterSettings.mCharacterPadding = 0.02f;
        characterSettings.mPenetrationRecoverySpeed = 1.0f;
        characterSettings.mPredictiveContactDistance = 0.1f;
        characterSettings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -settings.halfHeight - settings.radius);

        const JPH::RVec3 initialPos(startPosition[0], startPosition[1], startPosition[2]);
        characterVirtual_ = std::make_unique<JPH::CharacterVirtual>(
            &characterSettings,
            initialPos,
            JPH::Quat::sIdentity(),
            0,
            physicsSystem_);

        verticalVelocity_ = 0.0f;
        isGrounded_ = false;

        NEO_LOG_INFOF(
            "CharacterController",
            "Kinematic character controller initialized at (%.2f, %.2f, %.2f) Radius=%.2fm Height=%.2fm.",
            startPosition[0], startPosition[1], startPosition[2],
            settings.radius, settings.halfHeight * 2.0f + settings.radius * 2.0f);

        return true;
    }

    void KinematicCharacterController::Update(float deltaTime, const CharacterMovementInput& input)
    {
        if (characterVirtual_ == nullptr || physicsSystem_ == nullptr || tempAllocator_ == nullptr || deltaTime <= 0.0f)
        {
            return;
        }

        // Clamp delta time to avoid large physics tunneling steps
        const float dt = std::clamp(deltaTime, 0.0001f, 0.1f);

        const JPH::CharacterBase::EGroundState groundState = characterVirtual_->GetGroundState();
        isGrounded_ = (groundState == JPH::CharacterBase::EGroundState::OnGround);

        JPH::Vec3 linearVelocity(input.wishVelocity[0], 0.0f, input.wishVelocity[2]);

        if (input.flying)
        {
            // Creative / Flying mode: direct vertical control, no gravity
            linearVelocity.SetY(input.wishVelocity[1]);
            verticalVelocity_ = input.wishVelocity[1];
        }
        else
        {
            // Normal walking / jumping mode
            if (isGrounded_)
            {
                if (input.jump)
                {
                    verticalVelocity_ = input.jumpSpeed;
                    isGrounded_ = false;
                }
                else
                {
                    // Small downward bias to keep grounded when walking over small bumps
                    verticalVelocity_ = 0.0f;
                }
            }
            else
            {
                // Apply gravity
                verticalVelocity_ += input.gravity * dt;
                // Terminal velocity clamp
                verticalVelocity_ = std::max(verticalVelocity_, -65.0f);
            }

            linearVelocity.SetY(verticalVelocity_);
        }

        characterVirtual_->SetLinearVelocity(linearVelocity);

        // Extended update with auto-stepping stairs and floor-sticking
        JPH::CharacterVirtual::ExtendedUpdateSettings updateSettings{};
        updateSettings.mStickToFloorStepDown = JPH::Vec3(0.0f, -settings_.stepDownExtra, 0.0f);
        updateSettings.mWalkStairsStepUp = JPH::Vec3(0.0f, settings_.stepUpHeight, 0.0f);
        updateSettings.mWalkStairsMinStepForward = 0.02f;
        updateSettings.mWalkStairsStepForwardTest = 0.15f;
        updateSettings.mWalkStairsCosAngleForwardContact = std::cos(75.0f * (3.14159265f / 180.0f));

        const JPH::Vec3 gravityVector(0.0f, input.flying ? 0.0f : input.gravity, 0.0f);

        characterVirtual_->ExtendedUpdate(
            dt,
            gravityVector,
            updateSettings,
            sBroadPhaseFilter,
            sObjectFilter,
            sBodyFilter,
            sShapeFilter,
            *tempAllocator_);

        // Update velocity state after collision resolution
        const JPH::Vec3 resultingVel = characterVirtual_->GetLinearVelocity();
        if (!input.flying && isGrounded_ && resultingVel.GetY() < 0.0f)
        {
            verticalVelocity_ = 0.0f;
        }
        else
        {
            verticalVelocity_ = resultingVel.GetY();
        }
    }

    std::array<float, 3> KinematicCharacterController::GetPosition() const noexcept
    {
        if (characterVirtual_ == nullptr)
        {
            return fallbackPosition_;
        }

        const JPH::RVec3 pos = characterVirtual_->GetPosition();
        return { static_cast<float>(pos.GetX()), static_cast<float>(pos.GetY()), static_cast<float>(pos.GetZ()) };
    }

    void KinematicCharacterController::SetPosition(const std::array<float, 3>& position)
    {
        fallbackPosition_ = position;
        if (characterVirtual_ != nullptr)
        {
            characterVirtual_->SetPosition(JPH::RVec3(position[0], position[1], position[2]));
        }
    }

    std::array<float, 3> KinematicCharacterController::GetLinearVelocity() const noexcept
    {
        if (characterVirtual_ == nullptr)
        {
            return fallbackVelocity_;
        }

        const JPH::Vec3 vel = characterVirtual_->GetLinearVelocity();
        return { vel.GetX(), vel.GetY(), vel.GetZ() };
    }

    void KinematicCharacterController::SetLinearVelocity(const std::array<float, 3>& velocity)
    {
        fallbackVelocity_ = velocity;
        verticalVelocity_ = velocity[1];
        if (characterVirtual_ != nullptr)
        {
            characterVirtual_->SetLinearVelocity(JPH::Vec3(velocity[0], velocity[1], velocity[2]));
        }
    }

    CharacterGroundState KinematicCharacterController::GetGroundState() const noexcept
    {
        if (characterVirtual_ == nullptr)
        {
            return CharacterGroundState::InAir;
        }

        switch (characterVirtual_->GetGroundState())
        {
        case JPH::CharacterBase::EGroundState::OnGround:
            return CharacterGroundState::OnGround;
        case JPH::CharacterBase::EGroundState::OnSteepGround:
            return CharacterGroundState::OnSteepSlope;
        case JPH::CharacterBase::EGroundState::NotSupported:
            return CharacterGroundState::NotSupported;
        case JPH::CharacterBase::EGroundState::InAir:
        default:
            return CharacterGroundState::InAir;
        }
    }

    bool KinematicCharacterController::IsOnGround() const noexcept
    {
        return GetGroundState() == CharacterGroundState::OnGround;
    }

    void KinematicCharacterController::Teleport(const std::array<float, 3>& position)
    {
        SetPosition(position);
        SetLinearVelocity({ 0.0f, 0.0f, 0.0f });
        verticalVelocity_ = 0.0f;
    }
}
