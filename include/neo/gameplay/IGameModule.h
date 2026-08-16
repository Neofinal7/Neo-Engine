#pragma once

#include <cstdint>
#include <string>

namespace Neo::Gameplay
{
    struct GameInputState
    {
        float moveForward = 0.0f;  // +1 W, -1 S
        float moveRight = 0.0f;    // +1 D, -1 A
        float moveUp = 0.0f;       // +1 Space, -1 Shift
        float mouseDeltaX = 0.0f;
        float mouseDeltaY = 0.0f;
        bool jump = false;
        bool sprint = false;
        bool sneak = false;
        bool fly = false;
        bool primaryAction = false;   // Left click (e.g. mine block)
        bool secondaryAction = false; // Right click (e.g. place block)
        int selectedSlot = 1;         // Hotbar active slot (1-9)
    };

    class IGameModule
    {
    public:
        virtual ~IGameModule() = default;

        virtual bool OnInit() = 0;
        virtual void OnShutdown() = 0;
        virtual void OnUpdate(float deltaTime, const GameInputState& input) = 0;
        virtual void OnPhysicsUpdate(float fixedDeltaTime) = 0;
        virtual void OnRender() = 0;
    };
}
