#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <Windows.h>
#include <d3d12.h>
#include <dxgi.h>

namespace Neo::Engine::Internal
{
    inline constexpr UINT kFrameCount = 2;
    inline constexpr UINT kRtvDescriptorCount = kFrameCount;
    inline constexpr UINT kImGuiDescriptorCount = 1024;
    inline constexpr UINT kSceneSrvDescriptorCount = 8192;
    inline constexpr UINT kBindlessTextureDescriptorCount = kSceneSrvDescriptorCount;
    inline constexpr UINT kScenePermanentRtvDescriptorCount = 5;
    inline constexpr UINT kSceneRtvDescriptorCount = 64;
    inline constexpr DXGI_FORMAT kSceneColorFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
    inline constexpr DXGI_FORMAT kScenePresentationFormat = DXGI_FORMAT_R10G10B10A2_UNORM;
    inline constexpr DXGI_FORMAT kSceneDepthStencilFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
    inline constexpr DXGI_FORMAT kSceneDepthResourceFormat = DXGI_FORMAT_R24G8_TYPELESS;
    inline constexpr DXGI_FORMAT kSceneDepthSrvFormat = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    inline constexpr DXGI_FORMAT kSceneLinearDepthFormat = DXGI_FORMAT_R16_UNORM;
    inline constexpr UINT kSceneVertexCapacity = 8192;
    inline constexpr UINT kTextureArrayBatchTargetBytes = 64u * 1024u * 1024u;
    inline constexpr UINT kTextureArrayBatchMaxSlices = 256;
    inline constexpr UINT kMaterialTextureMaxAnisotropy = 16;
    inline constexpr UINT kMaxDirectionalLights = 4;
    inline constexpr UINT kMaxPointLights = 64;
    inline constexpr float kSidebarSplitterWidth = 6.0f;
    inline constexpr float kPhysicsFixedDelta = 1.0f / 60.0f;
    inline constexpr float kPhysicsPi = 3.14159265358979323846f;
    inline constexpr int kPhysicsMaxSubsteps = 8;
    inline constexpr uint32_t kPhysicsMaxBodies = 32768;
    // Leave enough room for dense scenes so Jolt does not drop narrow-phase work
    // when several moving bodies touch the same floor or stack.
    inline constexpr uint32_t kPhysicsMaxBodyPairs = 131072;
    inline constexpr uint32_t kPhysicsMaxContactConstraints = 65536;
    inline constexpr uint32_t kPhysicsBodyMutexes = 0;

    void ThrowIfFailed(HRESULT hr, const char* message);
    std::wstring Utf8ToWide(std::string_view text);
    D3D12_RESOURCE_BARRIER TransitionBarrier(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after);
    D3D12_RESOURCE_BARRIER TransitionBarrierSubresource(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after, UINT subresource);
    D3D12_RESOURCE_BARRIER UavBarrier(ID3D12Resource* resource);

    constexpr UINT CalcSubresourceIndex(UINT mipSlice, UINT arraySlice, UINT planeSlice, UINT mipLevels, UINT arraySize)
    {
        return mipSlice + (arraySlice * mipLevels) + (planeSlice * mipLevels * arraySize);
    }

    void TraceImpl(const char* fmt, ...);
    std::string ToLowerAsciiCopy(std::string_view text);
    bool EqualsAsciiIgnoreCase(std::string_view left, std::string_view right);

    template <std::size_t N>
    bool PathExtensionIsAny(const std::filesystem::path& path, const std::array<std::string_view, N>& extensions)
    {
        const std::string extension = path.extension().generic_string();
        return std::any_of(extensions.begin(), extensions.end(),
            [&](std::string_view candidate)
            {
                return EqualsAsciiIgnoreCase(extension, candidate);
            });
    }

    bool PickFolderDialog(HWND owner, std::filesystem::path& outPath);
    bool PickFilesDialog(HWND owner, std::vector<std::filesystem::path>& outPaths);
    std::filesystem::path MakeUniquePath(const std::filesystem::path& directory, const std::filesystem::path& fileName);
    std::string SanitizeAssetName(std::string name, std::string_view fallback);
}
