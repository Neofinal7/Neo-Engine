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
#include <iterator>
#include <limits>
#include <memory>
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
#include <d3d12shader.h>
#include <dxcapi.h>
#include <dxgi.h>
#include <dxgi1_6.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <FidelityFX/host/backends/dx12/ffx_dx12.h>
#include <FidelityFX/host/ffx_sssr.h>

#include <MaterialXRender/StbImageLoader.h>

#include "engine/rendering/MaterialX implementation/MaterialXGraphEditor/MaterialXGraphEditorSession.h"

#include <imgui.h>
#include <imgui_impl_dx12.h>
#include <imgui_impl_win32.h>
#include <imgui_internal.h>
#include <ImGuizmo.h>

#include <neo/core/FramePipeline.h>
#include <neo/core/Assets.h>
#include <neo/core/JobSystem.h>
#include <neo/core/Memory.h>
#include <neo/core/Project.h>
#include <neo/core/Platform.h>
#include <neo/core/Profiler.h>
#include <neo/assets/MeshImporter.h>
#include "engine/rendering/MaterialX implementation/MaterialXMaterialAsset.h"

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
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
    bool LoadHdrRgba32fViaMaterialX(
        const std::filesystem::path& texturePath,
        std::vector<float>& outPixels,
        UINT& outWidth,
        UINT& outHeight,
        std::string& outError)
    {
        const MaterialX::StbImageLoaderPtr loader = MaterialX::StbImageLoader::create();
        const MaterialX::ImagePtr image = loader != nullptr ? loader->loadImage(MaterialX::FilePath(texturePath.generic_string())) : nullptr;
        if (image == nullptr || image->getBaseType() != MaterialX::Image::BaseType::FLOAT)
        {
            outError = "Failed to open HDR texture: " + texturePath.generic_string();
            return false;
        }

        const unsigned int width = image->getWidth();
        const unsigned int height = image->getHeight();
        const unsigned int channelCount = image->getChannelCount();
        const float* loadedPixels = static_cast<const float*>(image->getResourceBuffer());
        if (width == 0 || height == 0 || channelCount == 0 || loadedPixels == nullptr)
        {
            outError = "Invalid HDR texture dimensions: " + texturePath.generic_string();
            return false;
        }

        outWidth = static_cast<UINT>(width);
        outHeight = static_cast<UINT>(height);
        outPixels.resize(static_cast<std::size_t>(outWidth) * static_cast<std::size_t>(outHeight) * 4u);
        for (UINT y = 0; y < outHeight; ++y)
        {
            for (UINT x = 0; x < outWidth; ++x)
            {
                const std::size_t sourceOffset = (static_cast<std::size_t>(y) * static_cast<std::size_t>(outWidth) + static_cast<std::size_t>(x)) * static_cast<std::size_t>(channelCount);
                const std::size_t destinationOffset = (static_cast<std::size_t>(y) * static_cast<std::size_t>(outWidth) + static_cast<std::size_t>(x)) * 4u;
                const float r = loadedPixels[sourceOffset + 0];
                const float g = channelCount > 1u ? loadedPixels[sourceOffset + 1] : r;
                const float b = channelCount > 2u ? loadedPixels[sourceOffset + 2] : r;
                const float a = channelCount > 3u ? loadedPixels[sourceOffset + 3] : 1.0f;
                outPixels[destinationOffset + 0] = r;
                outPixels[destinationOffset + 1] = g;
                outPixels[destinationOffset + 2] = b;
                outPixels[destinationOffset + 3] = a;
            }
        }

        return true;
    }

#include "engine/common/EngineAppCommon.inl"
#include "engine/common/EngineAppAssets.inl"
#include "engine/math/EngineAppGeometry.inl"
#include "engine/rendering/PostProcessVolume.inl"
#include "engine/common/ProjectSettings.inl"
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
    int EngineApp::Run(HINSTANCE instance, int showCommand)
    {
        EngineAppImpl app;
        return app.Run(instance, showCommand);
    }
}
