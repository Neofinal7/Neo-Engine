#pragma once

#include <array>
#include <cstdint>
#include <memory>

namespace JPH
{
    class CharacterVirtual;
    class PhysicsSystem;
    class TempAllocator;
}

namespace Neo::Physics
{
    enum class CharacterGroundState : std::uint8_t
    {
        OnGround,
        InAir,
        OnSteepSlope,
        NotSupported
    };

    struct CharacterMovementInput
    {
        std::array<float, 3> wishVelocity{ 0.0f, 0.0f, 0.0f }; // Desired horizontal / movement velocity in m/s
        bool jump = false;       // Trigger jump impulse
        bool sneak = false;      // Prevent walking off edges (sneak mode)
        bool flying = false;     // Noclip / creative flight mode (ignores gravity, allows vertical wishVelocity)
        float jumpSpeed = 8.5f;  // Jump impulse velocity (m/s)
        float gravity = -28.0f;  // Downward gravity acceleration (m/s^2)
    };

    struct CharacterSettings
    {
        float radius = 0.35f;            // Capsule radius (m)
        float halfHeight = 0.65f;        // Capsule half-height (total height = 2*halfHeight + 2*radius = 2.0m)
        float mass = 80.0f;              // Virtual mass for pushing dynamic objects (kg)
        float maxSlopeAngleDegrees = 50.0f; // Max walkable slope
        float stepUpHeight = 0.6f;       // Auto step-up height for stairs/slabs (m)
        float stepDownExtra = 0.5f;      // Stick-to-floor distance when descending stairs (m)
    };

    class KinematicCharacterController
    {
    public:
        KinematicCharacterController();
        ~KinematicCharacterController();

        bool Initialize(
            JPH::PhysicsSystem* physicsSystem,
            JPH::TempAllocator* tempAllocator,
            const std::array<float, 3>& startPosition,
            const CharacterSettings& settings = {});

        void Update(float deltaTime, const CharacterMovementInput& input);

        std::array<float, 3> GetPosition() const noexcept;
        void SetPosition(const std::array<float, 3>& position);

        std::array<float, 3> GetLinearVelocity() const noexcept;
        void SetLinearVelocity(const std::array<float, 3>& velocity);

        CharacterGroundState GetGroundState() const noexcept;
        bool IsOnGround() const noexcept;

        void Teleport(const std::array<float, 3>& position);

    private:
        JPH::PhysicsSystem* physicsSystem_ = nullptr;
        JPH::TempAllocator* tempAllocator_ = nullptr;
        std::unique_ptr<JPH::CharacterVirtual> characterVirtual_{};
        CharacterSettings settings_{};
        std::array<float, 3> fallbackPosition_{ 0.0f, 0.0f, 0.0f };
        std::array<float, 3> fallbackVelocity_{ 0.0f, 0.0f, 0.0f };
        float verticalVelocity_ = 0.0f;
        bool isGrounded_ = false;
    };
}
