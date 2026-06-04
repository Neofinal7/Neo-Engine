#include "neo/EngineApp.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <filesystem>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <map>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <system_error>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <thread>

#include <Windows.h>
#include <mmsystem.h>
#include <DirectXMath.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3d12shader.h>
#include <dxcapi.h>
#include <dxgi.h>
#include <dxgi1_6.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>


#include <imgui.h>
#include <imgui_impl_dx12.h>
#include <imgui_impl_win32.h>
#include <imgui_internal.h>
#include <ImGuizmo.h>
#include <entt/entt.hpp>

#include <neo/core/FramePipeline.h>
#include <neo/core/Assets.h>
#include <neo/core/JobSystem.h>
#include <neo/core/Memory.h>
#include <neo/core/Project.h>
#include <neo/core/Platform.h>
#include <neo/core/Profiler.h>
#include <neo/assets/MeshImporter.h>
#include "engine/common/EngineAppAssets.h"
#include "engine/common/EngineAppCommon.h"
#include "engine/rendering/PostProcessVolume.h"
#include "engine/rendering/MaterialShaderAssembly.h"
#include "engine/rendering/HlslMaterialAsset.h"
#include "engine/rendering/HlslMaterialEditorSession.h"
#include "engine/rendering/RendererAssetPaths.h"
#include "engine/rendering/SmaaShaderConfig.h"
#include "engine/common/ProjectSettings.h"

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemWithBarrier.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>

JPH_SUPPRESS_WARNINGS

using Microsoft::WRL::ComPtr;
using namespace JPH;

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace
{
    using namespace Neo::Engine::Internal;

#include "engine/math/EngineAppGeometry.inl"
#include "engine/math/EngineAppScene.inl"
#include "engine/physics/EngineAppPhysics.inl"
#include "engine/rendering/EngineAppRendererPart1.inl"
#include "engine/rendering/EngineAppRendererPart2.inl"
#include "engine/rendering/EngineAppRendererPart3.inl"

    class EngineAppImpl
    {
#include "engine/editor/EngineAppImplPart1.inl"
#include "engine/editor/EngineAppImplPart2.inl"
    };
}

namespace Neo
{
    int EngineApp::Run(HINSTANCE instance, int showCommand, const EngineAppLaunchOptions& options)
    {
        EngineAppImpl app(options);
        return app.Run(instance, showCommand);
    }
}
