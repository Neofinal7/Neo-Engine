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
#include <DirectXMath.h>
#include <d3d12.h>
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

#include <neo/core/FramePipeline.h>
#include <neo/core/Assets.h>
#include <neo/core/JobSystem.h>
#include <neo/core/Memory.h>
#include <neo/core/Project.h>
#include <neo/core/Platform.h>
#include <neo/core/Profiler.h>
#include <neo/assets/MeshImporter.h>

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
    constexpr UINT kFrameCount = 2;
    constexpr UINT kRtvDescriptorCount = kFrameCount;
    constexpr UINT kImGuiDescriptorCount = 32;
    constexpr UINT kSceneSrvDescriptorCount = 8192;
    constexpr UINT kBindlessTextureDescriptorCount = kSceneSrvDescriptorCount;
    constexpr UINT kSceneRtvDescriptorCount = 4;
    constexpr UINT kSceneVertexCapacity = 8192;
    constexpr std::size_t kMaxSelectionMeshOutlinePoints = 96;
    constexpr UINT kTextureArrayBatchTargetBytes = 64u * 1024u * 1024u;
    constexpr UINT kTextureArrayBatchMaxSlices = 256;
    constexpr UINT kMaxDirectionalLights = 4;
    constexpr UINT kMaxPointLights = 64;
    constexpr float kSidebarSplitterWidth = 6.0f;
    constexpr float kPhysicsFixedDelta = 1.0f / 60.0f;
    constexpr float kPhysicsPi = 3.14159265358979323846f;
    constexpr int kPhysicsMaxSubsteps = 8;
    constexpr uint32_t kPhysicsMaxBodies = 1024;
    constexpr uint32_t kPhysicsMaxBodyPairs = 1024;
    constexpr uint32_t kPhysicsMaxContactConstraints = 1024;
    constexpr uint32_t kPhysicsBodyMutexes = 0;

    void ThrowIfFailed(HRESULT hr, const char* message)
    {
        if (FAILED(hr))
        {
            throw std::runtime_error(message);
        }
    }

    std::wstring Utf8ToWide(std::string_view text)
    {
        if (text.empty())
        {
            return {};
        }

        const int wideLength = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
        if (wideLength <= 0)
        {
            return std::wstring(text.begin(), text.end());
        }

        std::wstring wideText(static_cast<std::size_t>(wideLength), L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), wideText.data(), wideLength);
        return wideText;
    }

    D3D12_RESOURCE_BARRIER TransitionBarrier(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
    {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
        barrier.Transition.pResource = resource;
        barrier.Transition.StateBefore = before;
        barrier.Transition.StateAfter = after;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        return barrier;
    }

    constexpr UINT CalcSubresourceIndex(UINT mipSlice, UINT arraySlice, UINT planeSlice, UINT mipLevels, UINT arraySize)
    {
        return mipSlice + (arraySlice * mipLevels) + (planeSlice * mipLevels * arraySize);
    }

    void TraceImpl(const char* fmt, ...)
    {
        char buffer[1024];
        va_list list;
        va_start(list, fmt);
        vsnprintf(buffer, sizeof(buffer), fmt, list);
        va_end(list);

        OutputDebugStringA(buffer);
        OutputDebugStringA("\n");
    }

    std::string ToLowerAsciiCopy(std::string_view text)
    {
        std::string lowered(text);
        std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char ch)
            {
                return static_cast<char>(std::tolower(ch));
            });
        return lowered;
    }

    bool EqualsAsciiIgnoreCase(std::string_view left, std::string_view right)
    {
        if (left.size() != right.size())
        {
            return false;
        }

        for (std::size_t index = 0; index < left.size(); ++index)
        {
            const unsigned char lhs = static_cast<unsigned char>(left[index]);
            const unsigned char rhs = static_cast<unsigned char>(right[index]);
            if (std::tolower(lhs) != std::tolower(rhs))
            {
                return false;
            }
        }
        return true;
    }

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

    bool PickFolderDialog(HWND owner, std::filesystem::path& outPath)
    {
        struct ComScope
        {
            HRESULT hr = E_FAIL;
            bool active = false;

            ComScope()
            {
                hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
                active = SUCCEEDED(hr);
            }

            ~ComScope()
            {
                if (active)
                {
                    CoUninitialize();
                }
            }
        };

        ComScope com;
        if (FAILED(com.hr) && com.hr != RPC_E_CHANGED_MODE)
        {
            return false;
        }

        ComPtr<IFileDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        {
            return false;
        }

        DWORD options = 0;
        if (FAILED(dialog->GetOptions(&options)))
        {
            return false;
        }

        options |= FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
        if (FAILED(dialog->SetOptions(options)))
        {
            return false;
        }

        if (FAILED(dialog->Show(owner)))
        {
            return false;
        }

        ComPtr<IShellItem> result;
        if (FAILED(dialog->GetResult(&result)))
        {
            return false;
        }

        PWSTR path = nullptr;
        if (FAILED(result->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        {
            return false;
        }

        outPath = path;
        CoTaskMemFree(path);
        return true;
    }

    bool PickFilesDialog(HWND owner, std::vector<std::filesystem::path>& outPaths)
    {
        struct ComScope
        {
            HRESULT hr = E_FAIL;
            bool active = false;

            ComScope()
            {
                hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
                active = SUCCEEDED(hr);
            }

            ~ComScope()
            {
                if (active)
                {
                    CoUninitialize();
                }
            }
        };

        ComScope com;
        if (FAILED(com.hr) && com.hr != RPC_E_CHANGED_MODE)
        {
            return false;
        }

        ComPtr<IFileOpenDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        {
            return false;
        }

        DWORD options = 0;
        if (FAILED(dialog->GetOptions(&options)))
        {
            return false;
        }

        options |= FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_ALLOWMULTISELECT;
        if (FAILED(dialog->SetOptions(options)))
        {
            return false;
        }

        if (FAILED(dialog->Show(owner)))
        {
            return false;
        }

        ComPtr<IShellItemArray> results;
        if (FAILED(dialog->GetResults(&results)))
        {
            return false;
        }

        DWORD count = 0;
        if (FAILED(results->GetCount(&count)))
        {
            return false;
        }

        outPaths.clear();
        outPaths.reserve(count);
        for (DWORD i = 0; i < count; ++i)
        {
            ComPtr<IShellItem> item;
            if (FAILED(results->GetItemAt(i, &item)))
            {
                continue;
            }

            PWSTR path = nullptr;
            if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
            {
                continue;
            }

            outPaths.emplace_back(path);
            CoTaskMemFree(path);
        }

        return !outPaths.empty();
    }

    std::filesystem::path MakeUniquePath(const std::filesystem::path& directory, const std::filesystem::path& fileName)
    {
        std::error_code ec;
        std::unordered_set<std::string> existingNames;
        bool directoryEnumerated = false;
        if (std::filesystem::exists(directory, ec) && !ec && std::filesystem::is_directory(directory, ec) && !ec)
        {
            directoryEnumerated = true;
            for (std::filesystem::directory_iterator it(directory, std::filesystem::directory_options::skip_permission_denied, ec), end;
                it != end && !ec;
                it.increment(ec))
            {
                existingNames.insert(ToLowerAsciiCopy(it->path().filename().generic_string()));
            }
        }
        else
        {
            ec.clear();
        }

        auto nameExists = [&](const std::filesystem::path& name)
            {
                if (directoryEnumerated)
                {
                    return existingNames.find(ToLowerAsciiCopy(name.generic_string())) != existingNames.end();
                }

                ec.clear();
                return std::filesystem::exists(directory / name, ec) && !ec;
            };

        std::filesystem::path candidate = fileName;
        if (!nameExists(candidate))
        {
            return directory / candidate;
        }

        const std::filesystem::path stem = fileName.stem();
        const std::filesystem::path extension = fileName.extension();
        for (int index = 1; index < 1000; ++index)
        {
            std::filesystem::path suffix = stem;
            suffix += "_" + std::to_string(index);
            suffix += extension;
            candidate = suffix;
            if (!nameExists(candidate))
            {
                return directory / candidate;
            }
        }

        return directory / (stem.string() + "_copy" + extension.string());
    }

    std::string SanitizeAssetName(std::string name, std::string_view fallback)
    {
        for (char& ch : name)
        {
            if (!(std::isalnum(static_cast<unsigned char>(ch)) != 0 || ch == '_' || ch == '-' || ch == ' '))
            {
                ch = '_';
            }
        }

        const auto first = std::find_if_not(name.begin(), name.end(), [](char ch)
            {
                return std::isspace(static_cast<unsigned char>(ch)) != 0;
            });
        const auto last = std::find_if_not(name.rbegin(), name.rend(), [](char ch)
            {
                return std::isspace(static_cast<unsigned char>(ch)) != 0;
            }).base();

        if (first >= last)
        {
            return std::string(fallback);
        }

        return std::string(first, last);
    }

    bool IsMeshAssetPath(const std::filesystem::path& path)
    {
        static constexpr std::array<std::string_view, 2> kExtensions{ ".neo-mesh", ".mesh" };
        return PathExtensionIsAny(path, kExtensions);
    }

    bool IsSourceMeshAssetPath(const std::filesystem::path& path)
    {
        static constexpr std::array<std::string_view, 4> kExtensions{ ".obj", ".fbx", ".gltf", ".glb" };
        return PathExtensionIsAny(path, kExtensions);
    }

    std::filesystem::path NativeMeshPathForSource(const std::filesystem::path& sourcePath)
    {
        std::filesystem::path nativePath = sourcePath;
        nativePath.replace_extension(".neo-mesh");
        return nativePath;
    }

    std::filesystem::path ResolveAssetPath(const std::filesystem::path& contentRoot, const std::string& assetPath)
    {
        if (assetPath.empty())
        {
            return {};
        }

        std::filesystem::path path(assetPath);
        if (path.is_absolute())
        {
            return path.lexically_normal();
        }

        return contentRoot.empty() ? path.lexically_normal() : (contentRoot / path).lexically_normal();
    }

    std::filesystem::path ResolveRuntimeMeshPath(const std::filesystem::path& contentRoot, const std::string& assetPath)
    {
        const std::filesystem::path resolvedPath = ResolveAssetPath(contentRoot, assetPath);
        if (resolvedPath.empty() || !IsSourceMeshAssetPath(resolvedPath))
        {
            return resolvedPath;
        }

        const std::filesystem::path nativePath = NativeMeshPathForSource(resolvedPath).lexically_normal();
        return nativePath;
    }

    bool IsTextureAssetPath(const std::filesystem::path& path)
    {
        static constexpr std::array<std::string_view, 5> kExtensions{ ".png", ".jpg", ".jpeg", ".tga", ".dds" };
        return PathExtensionIsAny(path, kExtensions);
    }

    bool IsSourceTextureAssetPath(const std::filesystem::path& path)
    {
        static constexpr std::array<std::string_view, 5> kExtensions{ ".png", ".jpg", ".jpeg", ".tga", ".dds" };
        return PathExtensionIsAny(path, kExtensions);
    }

    std::filesystem::path OptimizedTexturePathForSource(const std::filesystem::path& sourcePath)
    {
        std::filesystem::path optimizedPath = sourcePath;
        optimizedPath.replace_extension(".dds");
        return optimizedPath;
    }

    std::uint16_t PackRgb565(std::uint8_t r, std::uint8_t g, std::uint8_t b)
    {
        return static_cast<std::uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    }

    std::array<std::uint8_t, 3> UnpackRgb565(std::uint16_t value)
    {
        const std::uint8_t r5 = static_cast<std::uint8_t>((value >> 11) & 0x1F);
        const std::uint8_t g6 = static_cast<std::uint8_t>((value >> 5) & 0x3F);
        const std::uint8_t b5 = static_cast<std::uint8_t>(value & 0x1F);
        return {
            static_cast<std::uint8_t>((r5 << 3) | (r5 >> 2)),
            static_cast<std::uint8_t>((g6 << 2) | (g6 >> 4)),
            static_cast<std::uint8_t>((b5 << 3) | (b5 >> 2))
        };
    }

    void WriteU32(std::ofstream& file, std::uint32_t value)
    {
        file.write(reinterpret_cast<const char*>(&value), sizeof(value));
    }

    bool LoadImageRgba8ForProcessing(
        const std::filesystem::path& texturePath,
        std::vector<std::uint8_t>& outPixels,
        UINT& outWidth,
        UINT& outHeight,
        std::string& outError)
    {
        const HRESULT initHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(initHr) && initHr != RPC_E_CHANGED_MODE)
        {
            outError = "Failed to initialize COM for texture processing.";
            return false;
        }

        ComPtr<IWICImagingFactory> wicFactory;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFactory));
        if (FAILED(hr))
        {
            outError = "Failed to initialize WIC for texture processing.";
            return false;
        }

        ComPtr<IWICBitmapDecoder> decoder;
        hr = wicFactory->CreateDecoderFromFilename(texturePath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
        if (FAILED(hr))
        {
            outError = "Failed to open texture: " + texturePath.generic_string();
            return false;
        }

        ComPtr<IWICBitmapFrameDecode> frame;
        hr = decoder->GetFrame(0, &frame);
        if (FAILED(hr))
        {
            outError = "Failed to decode texture frame: " + texturePath.generic_string();
            return false;
        }

        hr = frame->GetSize(&outWidth, &outHeight);
        if (FAILED(hr) || outWidth == 0 || outHeight == 0)
        {
            outError = "Invalid texture dimensions: " + texturePath.generic_string();
            return false;
        }

        ComPtr<IWICFormatConverter> converter;
        hr = wicFactory->CreateFormatConverter(&converter);
        if (FAILED(hr))
        {
            outError = "Failed to create WIC texture converter.";
            return false;
        }

        hr = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
        if (FAILED(hr))
        {
            outError = "Failed to convert texture to RGBA8: " + texturePath.generic_string();
            return false;
        }

        outPixels.resize(static_cast<std::size_t>(outWidth) * static_cast<std::size_t>(outHeight) * 4u);
        hr = converter->CopyPixels(nullptr, outWidth * 4u, static_cast<UINT>(outPixels.size()), outPixels.data());
        if (FAILED(hr))
        {
            outError = "Failed to read texture pixels: " + texturePath.generic_string();
            return false;
        }

        return true;
    }

    void DownsampleToMaxDimension(std::vector<std::uint8_t>& pixels, UINT& width, UINT& height, UINT maxDimension)
    {
        if (width <= maxDimension && height <= maxDimension)
        {
            return;
        }

        const float scale = std::min(static_cast<float>(maxDimension) / static_cast<float>(width), static_cast<float>(maxDimension) / static_cast<float>(height));
        const UINT newWidth = std::max(1u, static_cast<UINT>(std::floor(static_cast<float>(width) * scale)));
        const UINT newHeight = std::max(1u, static_cast<UINT>(std::floor(static_cast<float>(height) * scale)));
        std::vector<std::uint8_t> resized(static_cast<std::size_t>(newWidth) * static_cast<std::size_t>(newHeight) * 4u);

        for (UINT y = 0; y < newHeight; ++y)
        {
            const UINT sourceY = std::min(height - 1u, static_cast<UINT>((static_cast<std::uint64_t>(y) * height) / newHeight));
            for (UINT x = 0; x < newWidth; ++x)
            {
                const UINT sourceX = std::min(width - 1u, static_cast<UINT>((static_cast<std::uint64_t>(x) * width) / newWidth));
                const std::size_t sourceOffset = (static_cast<std::size_t>(sourceY) * width + sourceX) * 4u;
                const std::size_t destinationOffset = (static_cast<std::size_t>(y) * newWidth + x) * 4u;
                std::memcpy(resized.data() + destinationOffset, pixels.data() + sourceOffset, 4u);
            }
        }

        pixels = std::move(resized);
        width = newWidth;
        height = newHeight;
    }

    std::vector<std::uint8_t> DownsampleHalfRgba8(const std::vector<std::uint8_t>& pixels, UINT width, UINT height, UINT& outWidth, UINT& outHeight)
    {
        outWidth = std::max(1u, width / 2u);
        outHeight = std::max(1u, height / 2u);
        std::vector<std::uint8_t> resized(static_cast<std::size_t>(outWidth) * static_cast<std::size_t>(outHeight) * 4u);

        for (UINT y = 0; y < outHeight; ++y)
        {
            for (UINT x = 0; x < outWidth; ++x)
            {
                std::uint32_t rgba[4]{};
                std::uint32_t sampleCount = 0;
                for (UINT offsetY = 0; offsetY < 2; ++offsetY)
                {
                    const UINT sourceY = std::min(height - 1u, y * 2u + offsetY);
                    for (UINT offsetX = 0; offsetX < 2; ++offsetX)
                    {
                        const UINT sourceX = std::min(width - 1u, x * 2u + offsetX);
                        const std::size_t sourceOffset = (static_cast<std::size_t>(sourceY) * width + sourceX) * 4u;
                        rgba[0] += pixels[sourceOffset + 0];
                        rgba[1] += pixels[sourceOffset + 1];
                        rgba[2] += pixels[sourceOffset + 2];
                        rgba[3] += pixels[sourceOffset + 3];
                        ++sampleCount;
                    }
                }

                const std::size_t destinationOffset = (static_cast<std::size_t>(y) * outWidth + x) * 4u;
                resized[destinationOffset + 0] = static_cast<std::uint8_t>(rgba[0] / sampleCount);
                resized[destinationOffset + 1] = static_cast<std::uint8_t>(rgba[1] / sampleCount);
                resized[destinationOffset + 2] = static_cast<std::uint8_t>(rgba[2] / sampleCount);
                resized[destinationOffset + 3] = static_cast<std::uint8_t>(rgba[3] / sampleCount);
            }
        }

        return resized;
    }

    std::vector<std::uint8_t> EncodeBc1Blocks(const std::vector<std::uint8_t>& pixels, UINT width, UINT height)
    {
        const UINT blockColumns = (width + 3u) / 4u;
        const UINT blockRows = (height + 3u) / 4u;
        std::vector<std::uint8_t> output(static_cast<std::size_t>(blockColumns) * blockRows * 8u);

        for (UINT blockY = 0; blockY < blockRows; ++blockY)
        {
            for (UINT blockX = 0; blockX < blockColumns; ++blockX)
            {
                std::array<std::array<std::uint8_t, 3>, 16> colors{};
                std::array<std::uint8_t, 3> minColor{ 255, 255, 255 };
                std::array<std::uint8_t, 3> maxColor{ 0, 0, 0 };

                for (UINT y = 0; y < 4; ++y)
                {
                    const UINT sourceY = std::min(height - 1u, blockY * 4u + y);
                    for (UINT x = 0; x < 4; ++x)
                    {
                        const UINT sourceX = std::min(width - 1u, blockX * 4u + x);
                        const std::size_t sourceOffset = (static_cast<std::size_t>(sourceY) * width + sourceX) * 4u;
                        std::array<std::uint8_t, 3> color{ pixels[sourceOffset + 0], pixels[sourceOffset + 1], pixels[sourceOffset + 2] };
                        colors[y * 4u + x] = color;
                        for (std::size_t channel = 0; channel < 3; ++channel)
                        {
                            minColor[channel] = std::min(minColor[channel], color[channel]);
                            maxColor[channel] = std::max(maxColor[channel], color[channel]);
                        }
                    }
                }

                std::uint16_t color0 = PackRgb565(maxColor[0], maxColor[1], maxColor[2]);
                std::uint16_t color1 = PackRgb565(minColor[0], minColor[1], minColor[2]);
                if (color0 <= color1)
                {
                    std::swap(color0, color1);
                }

                std::array<std::array<std::uint8_t, 3>, 4> palette{};
                palette[0] = UnpackRgb565(color0);
                palette[1] = UnpackRgb565(color1);
                for (std::size_t channel = 0; channel < 3; ++channel)
                {
                    palette[2][channel] = static_cast<std::uint8_t>((2u * palette[0][channel] + palette[1][channel]) / 3u);
                    palette[3][channel] = static_cast<std::uint8_t>((palette[0][channel] + 2u * palette[1][channel]) / 3u);
                }

                std::uint32_t selectors = 0;
                for (std::size_t index = 0; index < colors.size(); ++index)
                {
                    std::uint32_t best = 0;
                    std::uint32_t bestDistance = UINT32_MAX;
                    for (std::uint32_t paletteIndex = 0; paletteIndex < 4; ++paletteIndex)
                    {
                        const int dr = static_cast<int>(colors[index][0]) - static_cast<int>(palette[paletteIndex][0]);
                        const int dg = static_cast<int>(colors[index][1]) - static_cast<int>(palette[paletteIndex][1]);
                        const int db = static_cast<int>(colors[index][2]) - static_cast<int>(palette[paletteIndex][2]);
                        const std::uint32_t distance = static_cast<std::uint32_t>(dr * dr + dg * dg + db * db);
                        if (distance < bestDistance)
                        {
                            bestDistance = distance;
                            best = paletteIndex;
                        }
                    }
                    selectors |= best << (index * 2u);
                }

                const std::size_t blockOffset = (static_cast<std::size_t>(blockY) * blockColumns + blockX) * 8u;
                output[blockOffset + 0] = static_cast<std::uint8_t>(color0 & 0xFFu);
                output[blockOffset + 1] = static_cast<std::uint8_t>((color0 >> 8) & 0xFFu);
                output[blockOffset + 2] = static_cast<std::uint8_t>(color1 & 0xFFu);
                output[blockOffset + 3] = static_cast<std::uint8_t>((color1 >> 8) & 0xFFu);
                std::memcpy(output.data() + blockOffset + 4, &selectors, sizeof(selectors));
            }
        }

        return output;
    }

    struct EncodedBc1Mip
    {
        UINT width = 0;
        UINT height = 0;
        std::vector<std::uint8_t> blocks{};
    };

    UINT ExpectedMipCount(UINT width, UINT height)
    {
        UINT count = 1;
        while (width > 1u || height > 1u)
        {
            width = std::max(1u, width / 2u);
            height = std::max(1u, height / 2u);
            ++count;
        }
        return count;
    }

    bool ReadDdsDxt1Header(const std::filesystem::path& texturePath, UINT& outWidth, UINT& outHeight, UINT& outMipCount)
    {
        std::ifstream file(texturePath, std::ios::binary);
        if (!file)
        {
            return false;
        }

        auto readU32 = [&]() -> std::uint32_t
            {
                std::uint32_t value = 0;
                file.read(reinterpret_cast<char*>(&value), sizeof(value));
                return value;
            };

        char magic[4]{};
        file.read(magic, sizeof(magic));
        if (std::strncmp(magic, "DDS ", 4) != 0 || readU32() != 124u)
        {
            return false;
        }

        (void)readU32();
        outHeight = readU32();
        outWidth = readU32();
        (void)readU32();
        (void)readU32();
        outMipCount = std::max(1u, readU32());
        for (int i = 0; i < 11; ++i) { (void)readU32(); }
        const std::uint32_t pixelFormatSize = readU32();
        const std::uint32_t pixelFlags = readU32();
        const std::uint32_t fourCc = readU32();
        return file.good()
            && outWidth > 0
            && outHeight > 0
            && pixelFormatSize == 32u
            && (pixelFlags & 0x4u) != 0
            && fourCc == 0x31545844u;
    }

    bool LoadDdsDxt1TopMipRgba8ForProcessing(
        const std::filesystem::path& texturePath,
        std::vector<std::uint8_t>& outPixels,
        UINT& outWidth,
        UINT& outHeight,
        std::string& outError)
    {
        UINT mipCount = 0;
        if (!ReadDdsDxt1Header(texturePath, outWidth, outHeight, mipCount))
        {
            outError = "Only DXT1/BC1 DDS textures can be rebuilt right now: " + texturePath.generic_string();
            return false;
        }

        std::ifstream file(texturePath, std::ios::binary);
        if (!file)
        {
            outError = "Failed to open DDS texture: " + texturePath.generic_string();
            return false;
        }

        file.seekg(128, std::ios::beg);
        const std::size_t blockColumns = (static_cast<std::size_t>(outWidth) + 3u) / 4u;
        const std::size_t blockRows = (static_cast<std::size_t>(outHeight) + 3u) / 4u;
        std::vector<std::uint8_t> blocks(blockColumns * blockRows * 8u);
        file.read(reinterpret_cast<char*>(blocks.data()), static_cast<std::streamsize>(blocks.size()));
        if (!file)
        {
            outError = "Failed to read DDS top mip: " + texturePath.generic_string();
            return false;
        }

        outPixels.assign(static_cast<std::size_t>(outWidth) * static_cast<std::size_t>(outHeight) * 4u, 255u);
        for (std::size_t blockY = 0; blockY < blockRows; ++blockY)
        {
            for (std::size_t blockX = 0; blockX < blockColumns; ++blockX)
            {
                const std::size_t blockOffset = (blockY * blockColumns + blockX) * 8u;
                const std::uint16_t color0 = static_cast<std::uint16_t>(blocks[blockOffset + 0] | (static_cast<std::uint16_t>(blocks[blockOffset + 1]) << 8u));
                const std::uint16_t color1 = static_cast<std::uint16_t>(blocks[blockOffset + 2] | (static_cast<std::uint16_t>(blocks[blockOffset + 3]) << 8u));
                std::uint32_t selectors = 0;
                std::memcpy(&selectors, blocks.data() + blockOffset + 4u, sizeof(selectors));

                std::array<std::array<std::uint8_t, 4>, 4> palette{};
                const std::array<std::uint8_t, 3> rgb0 = UnpackRgb565(color0);
                const std::array<std::uint8_t, 3> rgb1 = UnpackRgb565(color1);
                for (std::size_t channel = 0; channel < 3u; ++channel)
                {
                    palette[0][channel] = rgb0[channel];
                    palette[1][channel] = rgb1[channel];
                }
                palette[0][3] = 255u;
                palette[1][3] = 255u;
                if (color0 > color1)
                {
                    for (std::size_t channel = 0; channel < 3u; ++channel)
                    {
                        palette[2][channel] = static_cast<std::uint8_t>((2u * palette[0][channel] + palette[1][channel]) / 3u);
                        palette[3][channel] = static_cast<std::uint8_t>((palette[0][channel] + 2u * palette[1][channel]) / 3u);
                    }
                    palette[2][3] = 255u;
                    palette[3][3] = 255u;
                }
                else
                {
                    for (std::size_t channel = 0; channel < 3u; ++channel)
                    {
                        palette[2][channel] = static_cast<std::uint8_t>((palette[0][channel] + palette[1][channel]) / 2u);
                        palette[3][channel] = 0u;
                    }
                    palette[2][3] = 255u;
                    palette[3][3] = 0u;
                }

                for (std::size_t y = 0; y < 4u; ++y)
                {
                    for (std::size_t x = 0; x < 4u; ++x)
                    {
                        const std::size_t pixelX = blockX * 4u + x;
                        const std::size_t pixelY = blockY * 4u + y;
                        if (pixelX >= outWidth || pixelY >= outHeight)
                        {
                            continue;
                        }

                        const std::uint32_t selector = (selectors >> ((y * 4u + x) * 2u)) & 0x3u;
                        const std::size_t pixelOffset = (pixelY * static_cast<std::size_t>(outWidth) + pixelX) * 4u;
                        outPixels[pixelOffset + 0] = palette[selector][0];
                        outPixels[pixelOffset + 1] = palette[selector][1];
                        outPixels[pixelOffset + 2] = palette[selector][2];
                        outPixels[pixelOffset + 3] = palette[selector][3];
                    }
                }
            }
        }

        return true;
    }

    bool WriteDdsDxt1(const std::filesystem::path& outputPath, UINT width, UINT height, const std::vector<EncodedBc1Mip>& mips, std::string& outError)
    {
        std::ofstream file(outputPath, std::ios::binary | std::ios::trunc);
        if (!file)
        {
            outError = "Failed to write optimized texture: " + outputPath.generic_string();
            return false;
        }

        std::size_t topMipBytes = mips.empty() ? 0 : mips.front().blocks.size();
        file.write("DDS ", 4);
        WriteU32(file, 124u);
        WriteU32(file, 0x000A100Fu);
        WriteU32(file, height);
        WriteU32(file, width);
        WriteU32(file, static_cast<std::uint32_t>(topMipBytes));
        WriteU32(file, 0u);
        WriteU32(file, static_cast<std::uint32_t>(std::max<std::size_t>(1u, mips.size())));
        for (int i = 0; i < 11; ++i) { WriteU32(file, 0u); }
        WriteU32(file, 32u);
        WriteU32(file, 0x00000004u);
        WriteU32(file, 0x31545844u);
        WriteU32(file, 0u);
        WriteU32(file, 0u);
        WriteU32(file, 0u);
        WriteU32(file, 0u);
        WriteU32(file, 0u);
        WriteU32(file, 0x00401008u);
        WriteU32(file, 0x00000008u);
        WriteU32(file, 0u);
        WriteU32(file, 0u);
        WriteU32(file, 0u);
        for (const EncodedBc1Mip& mip : mips)
        {
            file.write(reinterpret_cast<const char*>(mip.blocks.data()), static_cast<std::streamsize>(mip.blocks.size()));
        }
        return static_cast<bool>(file);
    }

    bool BuildDxt1Texture(const std::filesystem::path& sourcePath, std::filesystem::path& outOptimizedPath, std::string& outError)
    {
        if (!IsSourceTextureAssetPath(sourcePath))
        {
            return false;
        }

        std::vector<std::uint8_t> pixels;
        UINT width = 0;
        UINT height = 0;
        const std::string extension = ToLowerAsciiCopy(sourcePath.extension().generic_string());
        if (extension == ".dds")
        {
            if (!LoadDdsDxt1TopMipRgba8ForProcessing(sourcePath, pixels, width, height, outError))
            {
                return false;
            }
        }
        else if (!LoadImageRgba8ForProcessing(sourcePath, pixels, width, height, outError))
        {
            return false;
        }

        DownsampleToMaxDimension(pixels, width, height, 2048u);
        std::vector<EncodedBc1Mip> mips;
        std::vector<std::uint8_t> mipPixels = pixels;
        UINT mipWidth = width;
        UINT mipHeight = height;
        while (true)
        {
            EncodedBc1Mip mip{};
            mip.width = mipWidth;
            mip.height = mipHeight;
            mip.blocks = EncodeBc1Blocks(mipPixels, mipWidth, mipHeight);
            mips.push_back(std::move(mip));

            if (mipWidth == 1u && mipHeight == 1u)
            {
                break;
            }

            UINT nextWidth = 1;
            UINT nextHeight = 1;
            mipPixels = DownsampleHalfRgba8(mipPixels, mipWidth, mipHeight, nextWidth, nextHeight);
            mipWidth = nextWidth;
            mipHeight = nextHeight;
        }

        outOptimizedPath = OptimizedTexturePathForSource(sourcePath);
        return WriteDdsDxt1(outOptimizedPath, width, height, mips, outError);
    }

    const char* DefaultPbrShaderTemplate()
    {
        return R"(MaterialSurface EvaluateMaterial(MaterialInput input)
{
    MaterialSurface surface = DefaultMaterialSurface(input);
    return surface;
}
)";
    }

    enum class ContentCategory : int
    {
        All,
        Meshes,
        Textures,
        Audio,
        Data,
        Materials,
        Other
    };

    bool MatchesContentCategory(const Neo::Core::AssetRecord& asset, ContentCategory category)
    {
        switch (category)
        {
        case ContentCategory::All:
            return true;
        case ContentCategory::Meshes:
            return asset.type == "Mesh" || asset.type == "Source Mesh";
        case ContentCategory::Textures:
            return asset.type == "Texture";
        case ContentCategory::Audio:
            return asset.type == "Audio";
        case ContentCategory::Data:
            return asset.type == "Data";
        case ContentCategory::Materials:
            return asset.type == "Material" || asset.type == "Shader";
        case ContentCategory::Other:
            return asset.type == "File";
        default:
            return true;
        }
    }

#ifdef JPH_ENABLE_ASSERTS
    bool AssertFailedImpl(const char* expr, const char* message, const char* file, uint line)
    {
        std::string output = file;
        output += ":";
        output += std::to_string(line);
        output += ": (";
        output += expr;
        output += ") ";
        if (message != nullptr)
        {
            output += message;
        }
        OutputDebugStringA(output.c_str());
        OutputDebugStringA("\n");
        return true;
    }
#endif

    uint32_t GetPhysicsThreadCount()
    {
        const unsigned int hardwareThreads = std::thread::hardware_concurrency();
        if (hardwareThreads > 1)
        {
            return hardwareThreads - 1;
        }
        return 1;
    }

    struct Vec3f
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
    };

    Vec3f operator+(Vec3f lhs, const Vec3f& rhs)
    {
        lhs.x += rhs.x;
        lhs.y += rhs.y;
        lhs.z += rhs.z;
        return lhs;
    }

    Vec3f operator-(Vec3f lhs, const Vec3f& rhs)
    {
        lhs.x -= rhs.x;
        lhs.y -= rhs.y;
        lhs.z -= rhs.z;
        return lhs;
    }

    Vec3f operator*(Vec3f lhs, float scalar)
    {
        lhs.x *= scalar;
        lhs.y *= scalar;
        lhs.z *= scalar;
        return lhs;
    }

    Vec3f operator/(Vec3f lhs, float scalar)
    {
        lhs.x /= scalar;
        lhs.y /= scalar;
        lhs.z /= scalar;
        return lhs;
    }

    Vec3f& operator+=(Vec3f& lhs, const Vec3f& rhs)
    {
        lhs = lhs + rhs;
        return lhs;
    }

    Vec3f& operator-=(Vec3f& lhs, const Vec3f& rhs)
    {
        lhs = lhs - rhs;
        return lhs;
    }

    float Dot(const Vec3f& lhs, const Vec3f& rhs)
    {
        return lhs.x * rhs.x + lhs.y * rhs.y + lhs.z * rhs.z;
    }

    Vec3f Cross(const Vec3f& lhs, const Vec3f& rhs)
    {
        return Vec3f
        {
            lhs.y * rhs.z - lhs.z * rhs.y,
            lhs.z * rhs.x - lhs.x * rhs.z,
            lhs.x * rhs.y - lhs.y * rhs.x
        };
    }

    float LengthSquared(const Vec3f& value)
    {
        return Dot(value, value);
    }

    Vec3f Normalize(const Vec3f& value)
    {
        const float lengthSquared = LengthSquared(value);
        if (lengthSquared <= 0.000001f)
        {
            return Vec3f{};
        }

        const float inverseLength = 1.0f / std::sqrt(lengthSquared);
        return Vec3f
        {
            value.x * inverseLength,
            value.y * inverseLength,
            value.z * inverseLength
        };
    }

    Vec3f ComponentWiseMultiply(const Vec3f& lhs, const Vec3f& rhs)
    {
        return Vec3f
        {
            lhs.x * rhs.x,
            lhs.y * rhs.y,
            lhs.z * rhs.z
        };
    }

    Vec3f GetCameraForward(float yawDegrees, float pitchDegrees)
    {
        constexpr float kPi = 3.14159265358979323846f;
        const float yawRadians = yawDegrees * kPi / 180.0f;
        const float pitchRadians = pitchDegrees * kPi / 180.0f;

        const float cosPitch = std::cos(pitchRadians);
        return Normalize(Vec3f
            {
                std::sin(yawRadians) * cosPitch,
                std::sin(pitchRadians),
                std::cos(yawRadians) * cosPitch
            });
    }

    struct Vec4f
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        float w = 1.0f;
    };

    struct Mat4f
    {
        float m[4][4]{};
    };

    struct SceneVertex
    {
        std::array<float, 4> position{};
        std::array<float, 4> normal{};
        std::array<float, 4> color{};
    };

    Mat4f Identity()
    {
        Mat4f result{};
        result.m[0][0] = 1.0f;
        result.m[1][1] = 1.0f;
        result.m[2][2] = 1.0f;
        result.m[3][3] = 1.0f;
        return result;
    }

    Mat4f Multiply(const Mat4f& lhs, const Mat4f& rhs)
    {
        Mat4f result{};
        for (int row = 0; row < 4; ++row)
        {
            for (int col = 0; col < 4; ++col)
            {
                result.m[row][col] =
                    lhs.m[row][0] * rhs.m[0][col] +
                    lhs.m[row][1] * rhs.m[1][col] +
                    lhs.m[row][2] * rhs.m[2][col] +
                    lhs.m[row][3] * rhs.m[3][col];
            }
        }
        return result;
    }

    Mat4f Translation(const Vec3f& value)
    {
        Mat4f result = Identity();
        result.m[0][3] = value.x;
        result.m[1][3] = value.y;
        result.m[2][3] = value.z;
        return result;
    }

    Mat4f Scale(const Vec3f& value)
    {
        Mat4f result{};
        result.m[0][0] = value.x;
        result.m[1][1] = value.y;
        result.m[2][2] = value.z;
        result.m[3][3] = 1.0f;
        return result;
    }

    Mat4f RotationX(float degrees)
    {
        constexpr float kPi = 3.14159265358979323846f;
        const float radians = degrees * kPi / 180.0f;
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        Mat4f result = Identity();
        result.m[1][1] = c;
        result.m[1][2] = s;
        result.m[2][1] = -s;
        result.m[2][2] = c;
        return result;
    }

    Mat4f RotationY(float degrees)
    {
        constexpr float kPi = 3.14159265358979323846f;
        const float radians = degrees * kPi / 180.0f;
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        Mat4f result = Identity();
        result.m[0][0] = c;
        result.m[0][2] = s;
        result.m[2][0] = -s;
        result.m[2][2] = c;
        return result;
    }

    Mat4f RotationZ(float degrees)
    {
        constexpr float kPi = 3.14159265358979323846f;
        const float radians = degrees * kPi / 180.0f;
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        Mat4f result = Identity();
        result.m[0][0] = c;
        result.m[0][1] = s;
        result.m[1][0] = -s;
        result.m[1][1] = c;
        return result;
    }

    Mat4f PerspectiveFovLH(float fovYDegrees, float aspect, float zNear, float zFar)
    {
        constexpr float kPi = 3.14159265358979323846f;
        const float fovYRadians = fovYDegrees * kPi / 180.0f;
        const float yScale = 1.0f / std::tan(fovYRadians * 0.5f);
        const float xScale = yScale / aspect;

        Mat4f result{};
        result.m[0][0] = xScale;
        result.m[1][1] = yScale;
        result.m[2][2] = zFar / (zFar - zNear);
        result.m[2][3] = (-zNear * zFar) / (zFar - zNear);
        result.m[3][2] = 1.0f;
        return result;
    }

    Mat4f LookAtLH(const Vec3f& eye, const Vec3f& target, const Vec3f& up)
    {
        const Vec3f zAxis = Normalize(target - eye);
        const Vec3f xAxis = Normalize(Cross(up, zAxis));
        const Vec3f yAxis = Cross(zAxis, xAxis);

        Mat4f result = Identity();
        result.m[0][0] = xAxis.x;
        result.m[0][1] = xAxis.y;
        result.m[0][2] = xAxis.z;
        result.m[1][0] = yAxis.x;
        result.m[1][1] = yAxis.y;
        result.m[1][2] = yAxis.z;
        result.m[2][0] = zAxis.x;
        result.m[2][1] = zAxis.y;
        result.m[2][2] = zAxis.z;
        result.m[0][3] = -Dot(xAxis, eye);
        result.m[1][3] = -Dot(yAxis, eye);
        result.m[2][3] = -Dot(zAxis, eye);
        return result;
    }

    Vec4f TransformPoint(const Vec3f& value, const Mat4f& matrix)
    {
        return Vec4f
        {
            value.x * matrix.m[0][0] + value.y * matrix.m[0][1] + value.z * matrix.m[0][2] + matrix.m[0][3],
            value.x * matrix.m[1][0] + value.y * matrix.m[1][1] + value.z * matrix.m[1][2] + matrix.m[1][3],
            value.x * matrix.m[2][0] + value.y * matrix.m[2][1] + value.z * matrix.m[2][2] + matrix.m[2][3],
            value.x * matrix.m[3][0] + value.y * matrix.m[3][1] + value.z * matrix.m[3][2] + matrix.m[3][3]
        };
    }

    Vec3f TransformVector(const Vec3f& value, const Mat4f& matrix)
    {
        return Vec3f
        {
            value.x * matrix.m[0][0] + value.y * matrix.m[0][1] + value.z * matrix.m[0][2],
            value.x * matrix.m[1][0] + value.y * matrix.m[1][1] + value.z * matrix.m[1][2],
            value.x * matrix.m[2][0] + value.y * matrix.m[2][1] + value.z * matrix.m[2][2]
        };
    }

    std::array<float, 4> MakeColor(float r, float g, float b, float a = 1.0f)
    {
        return { r, g, b, a };
    }

    const std::array<Vec3f, 8> kUnitCubeCorners
    {
        Vec3f{ -0.5f, -0.5f, -0.5f },
        Vec3f{ -0.5f,  0.5f, -0.5f },
        Vec3f{  0.5f,  0.5f, -0.5f },
        Vec3f{  0.5f, -0.5f, -0.5f },
        Vec3f{ -0.5f, -0.5f,  0.5f },
        Vec3f{ -0.5f,  0.5f,  0.5f },
        Vec3f{  0.5f,  0.5f,  0.5f },
        Vec3f{  0.5f, -0.5f,  0.5f }
    };

    const std::array<std::array<int, 3>, 12> kCubeTriangles
    {
        std::array<int, 3>{ 0, 1, 2 },
        std::array<int, 3>{ 0, 2, 3 },
        std::array<int, 3>{ 4, 6, 5 },
        std::array<int, 3>{ 4, 7, 6 },
        std::array<int, 3>{ 4, 5, 1 },
        std::array<int, 3>{ 4, 1, 0 },
        std::array<int, 3>{ 3, 2, 6 },
        std::array<int, 3>{ 3, 6, 7 },
        std::array<int, 3>{ 1, 5, 6 },
        std::array<int, 3>{ 1, 6, 2 },
        std::array<int, 3>{ 4, 0, 3 },
        std::array<int, 3>{ 4, 3, 7 }
    };

    const std::array<std::array<int, 2>, 12> kCubeEdges
    {
        std::array<int, 2>{ 0, 1 },
        std::array<int, 2>{ 1, 2 },
        std::array<int, 2>{ 2, 3 },
        std::array<int, 2>{ 3, 0 },
        std::array<int, 2>{ 4, 5 },
        std::array<int, 2>{ 5, 6 },
        std::array<int, 2>{ 6, 7 },
        std::array<int, 2>{ 7, 4 },
        std::array<int, 2>{ 0, 4 },
        std::array<int, 2>{ 1, 5 },
        std::array<int, 2>{ 2, 6 },
        std::array<int, 2>{ 3, 7 }
    };

    const std::array<std::array<int, 4>, 6> kCubeFaces
    {
        std::array<int, 4>{ 0, 1, 2, 3 },
        std::array<int, 4>{ 4, 7, 6, 5 },
        std::array<int, 4>{ 0, 4, 5, 1 },
        std::array<int, 4>{ 3, 2, 6, 7 },
        std::array<int, 4>{ 1, 5, 6, 2 },
        std::array<int, 4>{ 0, 3, 7, 4 }
    };

    const std::array<Vec3f, 6> kCubeFaceNormals
    {
        Vec3f{ 0.0f, 0.0f, -1.0f },
        Vec3f{ 0.0f, 0.0f, 1.0f },
        Vec3f{ -1.0f, 0.0f, 0.0f },
        Vec3f{ 1.0f, 0.0f, 0.0f },
        Vec3f{ 0.0f, 1.0f, 0.0f },
        Vec3f{ 0.0f, -1.0f, 0.0f }
    };

    void AppendVertex(std::vector<SceneVertex>& output, const Vec4f& position, const Vec3f& normal, const std::array<float, 4>& color)
    {
        output.push_back(SceneVertex{
            { position.x, position.y, position.z, position.w },
            { normal.x, normal.y, normal.z, 0.0f },
            color });
    }

    void AppendLine(std::vector<SceneVertex>& output, const Vec3f& start, const Vec3f& end, const Mat4f& /*viewProj*/, const std::array<float, 4>& color)
    {
        AppendVertex(output, Vec4f{ start.x, start.y, start.z, 1.0f }, Vec3f{}, color);
        AppendVertex(output, Vec4f{ end.x, end.y, end.z, 1.0f }, Vec3f{}, color);
    }

    void AppendLine(std::vector<SceneVertex>& output, const Vec4f& start, const Vec4f& end, const std::array<float, 4>& color)
    {
        AppendVertex(output, start, Vec3f{}, color);
        AppendVertex(output, end, Vec3f{}, color);
    }

    void AppendCube(std::vector<SceneVertex>& output, const Mat4f& model, const Mat4f& /*viewProj*/, const std::array<float, 4>& color)
    {
        std::array<Vec4f, kUnitCubeCorners.size()> transformedCorners{};
        for (std::size_t cornerIndex = 0; cornerIndex < kUnitCubeCorners.size(); ++cornerIndex)
        {
            transformedCorners[cornerIndex] = TransformPoint(kUnitCubeCorners[cornerIndex], model);
        }

        std::array<Vec3f, kCubeFaceNormals.size()> transformedNormals{};
        for (std::size_t faceIndex = 0; faceIndex < kCubeFaceNormals.size(); ++faceIndex)
        {
            transformedNormals[faceIndex] = Normalize(TransformVector(kCubeFaceNormals[faceIndex], model));
        }

        for (std::size_t faceIndex = 0; faceIndex < kCubeFaces.size(); ++faceIndex)
        {
            const auto& face = kCubeFaces[faceIndex];
            const Vec3f& faceNormal = transformedNormals[faceIndex];

            AppendVertex(output, transformedCorners[static_cast<std::size_t>(face[0])], faceNormal, color);
            AppendVertex(output, transformedCorners[static_cast<std::size_t>(face[1])], faceNormal, color);
            AppendVertex(output, transformedCorners[static_cast<std::size_t>(face[2])], faceNormal, color);

            AppendVertex(output, transformedCorners[static_cast<std::size_t>(face[0])], faceNormal, color);
            AppendVertex(output, transformedCorners[static_cast<std::size_t>(face[2])], faceNormal, color);
            AppendVertex(output, transformedCorners[static_cast<std::size_t>(face[3])], faceNormal, color);
        }
    }

    void AppendWireCube(std::vector<SceneVertex>& output, const Mat4f& model, const Mat4f& /*viewProj*/, const std::array<float, 4>& color)
    {
        std::array<Vec4f, kUnitCubeCorners.size()> transformedCorners{};
        for (std::size_t cornerIndex = 0; cornerIndex < kUnitCubeCorners.size(); ++cornerIndex)
        {
            transformedCorners[cornerIndex] = TransformPoint(kUnitCubeCorners[cornerIndex], model);
        }

        for (const auto& edge : kCubeEdges)
        {
            AppendLine(
                output,
                transformedCorners[static_cast<std::size_t>(edge[0])],
                transformedCorners[static_cast<std::size_t>(edge[1])],
                color);
        }
    }

    bool ProjectToViewport(const Vec3f& point, const Mat4f& viewProj, const ImVec2& viewportPos, const ImVec2& viewportSize, ImVec2& outScreen)
    {
        const Vec4f clip = TransformPoint(point, viewProj);
        if (clip.w <= 0.0001f)
        {
            return false;
        }

        const float ndcX = clip.x / clip.w;
        const float ndcY = clip.y / clip.w;
        const float ndcZ = clip.z / clip.w;
        if (ndcX < -1.2f || ndcX > 1.2f || ndcY < -1.2f || ndcY > 1.2f || ndcZ < 0.0f || ndcZ > 1.0f)
        {
            return false;
        }

        outScreen.x = viewportPos.x + (ndcX * 0.5f + 0.5f) * viewportSize.x;
        outScreen.y = viewportPos.y + (1.0f - (ndcY * 0.5f + 0.5f)) * viewportSize.y;
        return true;
    }

    float Cross2D(const ImVec2& origin, const ImVec2& a, const ImVec2& b)
    {
        return (a.x - origin.x) * (b.y - origin.y) - (a.y - origin.y) * (b.x - origin.x);
    }

    std::vector<ImVec2> BuildConvexHull(std::vector<ImVec2> points)
    {
        if (points.size() <= 2)
        {
            return points;
        }

        std::sort(points.begin(), points.end(), [](const ImVec2& lhs, const ImVec2& rhs)
            {
                if (lhs.x == rhs.x)
                {
                    return lhs.y < rhs.y;
                }
                return lhs.x < rhs.x;
            });

        points.erase(std::unique(points.begin(), points.end(), [](const ImVec2& lhs, const ImVec2& rhs)
            {
                return std::abs(lhs.x - rhs.x) < 0.5f && std::abs(lhs.y - rhs.y) < 0.5f;
            }), points.end());

        if (points.size() <= 2)
        {
            return points;
        }

        std::vector<ImVec2> hull;
        hull.reserve(points.size() * 2);
        for (const ImVec2& point : points)
        {
            while (hull.size() >= 2 && Cross2D(hull[hull.size() - 2], hull.back(), point) <= 0.0f)
            {
                hull.pop_back();
            }
            hull.push_back(point);
        }

        const std::size_t lowerSize = hull.size();
        for (auto it = points.rbegin() + 1; it != points.rend(); ++it)
        {
            while (hull.size() > lowerSize && Cross2D(hull[hull.size() - 2], hull.back(), *it) <= 0.0f)
            {
                hull.pop_back();
            }
            hull.push_back(*it);
        }

        if (!hull.empty())
        {
            hull.pop_back();
        }
        return hull;
    }

    struct TransformState
    {
        std::array<float, 3> position{ 0.0f, 0.0f, 0.0f };
        std::array<float, 3> rotation{ 0.0f, 0.0f, 0.0f };
        std::array<float, 3> scale{ 1.0f, 1.0f, 1.0f };
    };

    Mat4f ComposeRotationMatrix(const std::array<float, 3>& rotation)
    {
        return Multiply(Multiply(RotationZ(rotation[2]), RotationY(rotation[1])), RotationX(rotation[0]));
    }

    Mat4f ComposeTransform(const TransformState& transform)
    {
        const Vec3f position{ transform.position[0], transform.position[1], transform.position[2] };
        const Vec3f scale{ transform.scale[0], transform.scale[1], transform.scale[2] };
        const Mat4f scaleMatrix = Scale(scale);
        const Mat4f rotationMatrix = ComposeRotationMatrix(transform.rotation);
        return Multiply(Translation(position), Multiply(rotationMatrix, scaleMatrix));
    }

    Mat4f ComposeNormalTransform(const TransformState& transform)
    {
        const Vec3f inverseScale
        {
            std::fabs(transform.scale[0]) > 0.00001f ? 1.0f / transform.scale[0] : 0.0f,
            std::fabs(transform.scale[1]) > 0.00001f ? 1.0f / transform.scale[1] : 0.0f,
            std::fabs(transform.scale[2]) > 0.00001f ? 1.0f / transform.scale[2] : 0.0f
        };

        return Multiply(ComposeRotationMatrix(transform.rotation), Scale(inverseScale));
    }

    void ToColumnMajorMatrix(const Mat4f& matrix, float out[16])
    {
        for (int row = 0; row < 4; ++row)
        {
            for (int col = 0; col < 4; ++col)
            {
                out[col * 4 + row] = matrix.m[row][col];
            }
        }
    }

    Mat4f FromColumnMajorMatrix(const float values[16])
    {
        Mat4f matrix{};
        for (int row = 0; row < 4; ++row)
        {
            for (int col = 0; col < 4; ++col)
            {
                matrix.m[row][col] = values[col * 4 + row];
            }
        }
        return matrix;
    }

    Mat4f InverseMatrix(const Mat4f& matrix)
    {
        DirectX::XMFLOAT4X4 directXMatrix{};
        for (int row = 0; row < 4; ++row)
        {
            for (int col = 0; col < 4; ++col)
            {
                directXMatrix.m[row][col] = matrix.m[row][col];
            }
        }

        const DirectX::XMMATRIX loaded = DirectX::XMLoadFloat4x4(&directXMatrix);
        DirectX::XMVECTOR determinant{};
        const DirectX::XMMATRIX inverse = DirectX::XMMatrixInverse(&determinant, loaded);
        DirectX::XMStoreFloat4x4(&directXMatrix, inverse);

        Mat4f result{};
        for (int row = 0; row < 4; ++row)
        {
            for (int col = 0; col < 4; ++col)
            {
                result.m[row][col] = directXMatrix.m[row][col];
            }
        }
        return result;
    }

    TransformState TransformFromColumnMajorMatrix(const float values[16])
    {
        float translation[3]{};
        float rotation[3]{};
        float scale[3]{};
        ImGuizmo::DecomposeMatrixToComponents(values, translation, rotation, scale);

        TransformState transform{};
        transform.position = { translation[0], translation[1], translation[2] };
        transform.rotation = { rotation[0], rotation[1], rotation[2] };
        transform.scale = { scale[0], scale[1], scale[2] };
        return transform;
    }

    float NormalizeDegrees(float degrees)
    {
        degrees = std::fmod(degrees, 360.0f);
        if (degrees > 180.0f)
        {
            degrees -= 360.0f;
        }
        else if (degrees < -180.0f)
        {
            degrees += 360.0f;
        }
        return degrees;
    }

    Vec3f ExtractPoint3(const Vec4f& value)
    {
        return Vec3f{ value.x, value.y, value.z };
    }

    bool TryExtractHomogeneousPoint3(const Vec4f& value, Vec3f& outPoint)
    {
        if (std::fabs(value.w) <= 0.000001f)
        {
            return false;
        }

        const float inverseW = 1.0f / value.w;
        outPoint = Vec3f{ value.x * inverseW, value.y * inverseW, value.z * inverseW };
        return std::isfinite(outPoint.x) && std::isfinite(outPoint.y) && std::isfinite(outPoint.z);
    }

    std::array<float, 4> BrightenColor(const std::array<float, 4>& color, float factor)
    {
        return MakeColor(
            std::clamp(color[0] * factor, 0.0f, 1.0f),
            std::clamp(color[1] * factor, 0.0f, 1.0f),
            std::clamp(color[2] * factor, 0.0f, 1.0f),
            color[3]);
    }

    std::array<float, 4> MultiplyColors(const std::array<float, 4>& lhs, const std::array<float, 4>& rhs)
    {
        return
        {
            lhs[0] * rhs[0],
            lhs[1] * rhs[1],
            lhs[2] * rhs[2],
            lhs[3] * rhs[3]
        };
    }

    struct Bounds3f
    {
        Vec3f min
        {
            std::numeric_limits<float>::max(),
            std::numeric_limits<float>::max(),
            std::numeric_limits<float>::max()
        };
        Vec3f max
        {
            -std::numeric_limits<float>::max(),
            -std::numeric_limits<float>::max(),
            -std::numeric_limits<float>::max()
        };
        bool valid = false;
    };

    void ExpandBounds(Bounds3f& bounds, const Vec3f& point)
    {
        if (!bounds.valid)
        {
            bounds.min = point;
            bounds.max = point;
            bounds.valid = true;
            return;
        }

        bounds.min.x = std::min(bounds.min.x, point.x);
        bounds.min.y = std::min(bounds.min.y, point.y);
        bounds.min.z = std::min(bounds.min.z, point.z);
        bounds.max.x = std::max(bounds.max.x, point.x);
        bounds.max.y = std::max(bounds.max.y, point.y);
        bounds.max.z = std::max(bounds.max.z, point.z);
    }

    bool RayIntersectsBounds(const Vec3f& origin, const Vec3f& direction, const Bounds3f& bounds, float& outDistance)
    {
        if (!bounds.valid)
        {
            return false;
        }

        float tMin = 0.0f;
        float tMax = FLT_MAX;

        auto intersectAxis = [&](float axisOrigin, float axisDirection, float axisMin, float axisMax) -> bool
            {
                if (std::fabs(axisDirection) <= 0.000001f)
                {
                    return axisOrigin >= axisMin && axisOrigin <= axisMax;
                }

                float axisT0 = (axisMin - axisOrigin) / axisDirection;
                float axisT1 = (axisMax - axisOrigin) / axisDirection;
                if (axisT0 > axisT1)
                {
                    std::swap(axisT0, axisT1);
                }

                tMin = std::max(tMin, axisT0);
                tMax = std::min(tMax, axisT1);
                return tMin <= tMax;
            };

        if (!intersectAxis(origin.x, direction.x, bounds.min.x, bounds.max.x)
            || !intersectAxis(origin.y, direction.y, bounds.min.y, bounds.max.y)
            || !intersectAxis(origin.z, direction.z, bounds.min.z, bounds.max.z))
        {
            return false;
        }

        outDistance = tMin;
        return outDistance >= 0.0f;
    }

    bool RayIntersectsTriangle(
        const Vec3f& origin,
        const Vec3f& direction,
        const Vec3f& p0,
        const Vec3f& p1,
        const Vec3f& p2,
        float& outDistance)
    {
        constexpr float kEpsilon = 0.000001f;
        const Vec3f edge01 = p1 - p0;
        const Vec3f edge02 = p2 - p0;
        const Vec3f pvec = Cross(direction, edge02);
        const float determinant = Dot(edge01, pvec);
        if (std::fabs(determinant) <= kEpsilon)
        {
            return false;
        }

        const float inverseDeterminant = 1.0f / determinant;
        const Vec3f tvec = origin - p0;
        const float u = Dot(tvec, pvec) * inverseDeterminant;
        if (u < 0.0f || u > 1.0f)
        {
            return false;
        }

        const Vec3f qvec = Cross(tvec, edge01);
        const float v = Dot(direction, qvec) * inverseDeterminant;
        if (v < 0.0f || u + v > 1.0f)
        {
            return false;
        }

        const float distance = Dot(edge02, qvec) * inverseDeterminant;
        if (distance < 0.0f)
        {
            return false;
        }

        outDistance = distance;
        return true;
    }

    std::array<Vec3f, 8> BoundsCorners(const Bounds3f& bounds)
    {
        return
        {
            Vec3f{ bounds.min.x, bounds.min.y, bounds.min.z },
            Vec3f{ bounds.min.x, bounds.max.y, bounds.min.z },
            Vec3f{ bounds.max.x, bounds.max.y, bounds.min.z },
            Vec3f{ bounds.max.x, bounds.min.y, bounds.min.z },
            Vec3f{ bounds.min.x, bounds.min.y, bounds.max.z },
            Vec3f{ bounds.min.x, bounds.max.y, bounds.max.z },
            Vec3f{ bounds.max.x, bounds.max.y, bounds.max.z },
            Vec3f{ bounds.max.x, bounds.min.y, bounds.max.z }
        };
    }

    void AppendWireBounds(std::vector<SceneVertex>& output, const Bounds3f& bounds, const Mat4f& model, const Mat4f& /*viewProj*/, const std::array<float, 4>& color)
    {
        if (!bounds.valid)
        {
            return;
        }

        const std::array<Vec3f, 8> corners = BoundsCorners(bounds);
        std::array<Vec4f, 8> transformedCorners{};
        for (std::size_t cornerIndex = 0; cornerIndex < corners.size(); ++cornerIndex)
        {
            transformedCorners[cornerIndex] = TransformPoint(corners[cornerIndex], model);
        }

        for (const auto& edge : kCubeEdges)
        {
            AppendLine(
                output,
                transformedCorners[static_cast<std::size_t>(edge[0])],
                transformedCorners[static_cast<std::size_t>(edge[1])],
                color);
        }
    }

    const std::array<Vec3f, 5> kCameraGlyphLocalPoints
    {
        Vec3f{ 0.0f, 0.0f, 0.0f },
        Vec3f{ -0.65f, 0.45f, 1.1f },
        Vec3f{ 0.65f, 0.45f, 1.1f },
        Vec3f{ 0.65f, -0.45f, 1.1f },
        Vec3f{ -0.65f, -0.45f, 1.1f }
    };

    void AppendCameraGlyph(std::vector<SceneVertex>& output, const TransformState& transform, const Mat4f& /*viewProj*/, const std::array<float, 4>& color)
    {
        const Mat4f model = ComposeTransform(transform);
        std::array<Vec4f, 5> transformedPoints{};
        for (std::size_t i = 0; i < kCameraGlyphLocalPoints.size(); ++i)
        {
            transformedPoints[i] = TransformPoint(kCameraGlyphLocalPoints[i], model);
        }

        AppendLine(output, transformedPoints[0], transformedPoints[1], color);
        AppendLine(output, transformedPoints[0], transformedPoints[2], color);
        AppendLine(output, transformedPoints[0], transformedPoints[3], color);
        AppendLine(output, transformedPoints[0], transformedPoints[4], color);

        AppendLine(output, transformedPoints[1], transformedPoints[2], color);
        AppendLine(output, transformedPoints[2], transformedPoints[3], color);
        AppendLine(output, transformedPoints[3], transformedPoints[4], color);
        AppendLine(output, transformedPoints[4], transformedPoints[1], color);
    }

    void AppendDirectionalLightGlyph(std::vector<SceneVertex>& output, const TransformState& transform, const Mat4f& /*viewProj*/, const std::array<float, 4>& color)
    {
        const Mat4f model = ComposeTransform(transform);
        const std::array<Vec3f, 7> localPoints
        {
            Vec3f{ 0.0f, 0.0f, 0.0f },
            Vec3f{ 0.0f, 0.0f, 1.35f },
            Vec3f{ -0.24f, 0.18f, 0.88f },
            Vec3f{ 0.24f, 0.18f, 0.88f },
            Vec3f{ 0.24f, -0.18f, 0.88f },
            Vec3f{ -0.24f, -0.18f, 0.88f },
            Vec3f{ 0.0f, 0.0f, 1.8f }
        };

        std::array<Vec4f, 7> transformed{};
        for (std::size_t i = 0; i < localPoints.size(); ++i)
        {
            transformed[i] = TransformPoint(localPoints[i], model);
        }

        AppendLine(output, transformed[0], transformed[1], color);
        AppendLine(output, transformed[1], transformed[2], color);
        AppendLine(output, transformed[1], transformed[3], color);
        AppendLine(output, transformed[1], transformed[4], color);
        AppendLine(output, transformed[1], transformed[5], color);
        AppendLine(output, transformed[1], transformed[6], color);
    }

    void AppendPointLightGlyph(std::vector<SceneVertex>& output, const TransformState& transform, float range, const Mat4f& /*viewProj*/, const std::array<float, 4>& color)
    {
        const float radius = std::clamp(range * 0.08f, 0.25f, 1.4f);
        const Mat4f model = Multiply(Translation(Vec3f{ transform.position[0], transform.position[1], transform.position[2] }), Scale(Vec3f{ radius, radius, radius }));
        const std::array<Vec3f, 6> localPoints
        {
            Vec3f{ -1.0f, 0.0f, 0.0f },
            Vec3f{ 1.0f, 0.0f, 0.0f },
            Vec3f{ 0.0f, -1.0f, 0.0f },
            Vec3f{ 0.0f, 1.0f, 0.0f },
            Vec3f{ 0.0f, 0.0f, -1.0f },
            Vec3f{ 0.0f, 0.0f, 1.0f }
        };

        std::array<Vec4f, 6> transformed{};
        for (std::size_t i = 0; i < localPoints.size(); ++i)
        {
            transformed[i] = TransformPoint(localPoints[i], model);
        }

        AppendLine(output, transformed[0], transformed[1], color);
        AppendLine(output, transformed[2], transformed[3], color);
        AppendLine(output, transformed[4], transformed[5], color);
    }

    struct MaterialState
    {
        std::string shaderPath{};
        std::string baseColorTexture{};
        std::string normalTexture{};
        std::string metallicTexture{};
        std::string roughnessTexture{};
        std::string specularTexture{};
    };

    enum class TextureSemantic : std::uint8_t
    {
        BaseColor = 0,
        Normal = 1,
        Metallic = 2,
        Roughness = 3,
        Specular = 4
    };

    struct LightState
    {
        std::array<float, 3> color{ 1.0f, 1.0f, 1.0f };
        float intensity = 4.0f;
        float range = 8.0f;
        float sourceRadius = 1.0f;
        float falloff = 2.0f;
        float diffuseStrength = 1.0f;
        float specularStrength = 1.0f;
        float sunIntensity = 1.2f;
        float sunSize = 0.006f;
    };

    struct SkyState
    {
        std::array<float, 3> horizonColor{ 0.70f, 0.84f, 1.0f };
        std::array<float, 3> groundColor{ 0.015f, 0.018f, 0.022f };
        float density = 1.25f;
        float haze = 0.35f;
    };

    enum class SceneNodeKind
    {
        EditorCamera = 0,
        SceneCamera = 1,
        PhysicsFloor = 2,
        DynamicBox = 3,
        StaticBox = 4,
        StaticMesh = 5,
        DirectionalLight = 6,
        PointLight = 7,
        SkyAtmosphere = 8,
        SkyLight = 9
    };

    enum class NodeMobility
    {
        Static = 0,
        Movable = 1
    };

    struct PhysicsState
    {
        bool simulate = false;
        float mass = 1.0f;
        float friction = 0.45f;
        float restitution = 0.05f;
        float linearDamping = 0.05f;
        float angularDamping = 0.05f;
    };

    enum class MeshCollisionMode
    {
        None = 0,
        SimpleBox = 1,
        CustomBox = 2,
        ComplexMesh = 3,
        CustomSphere = 4,
        CustomCapsule = 5
    };

    enum class StaticMeshPreviewMode
    {
        Solid = 0,
        Wireframe = 1
    };

    struct MeshCollisionSettings
    {
        MeshCollisionMode mode = MeshCollisionMode::None;
        std::array<float, 3> customBoxCenter{ 0.0f, 0.0f, 0.0f };
        std::array<float, 3> customShapeRotation{ 0.0f, 0.0f, 0.0f };
        std::array<float, 3> customBoxHalfExtent{ 0.5f, 0.5f, 0.5f };
        float customSphereRadius = 0.5f;
        float customCapsuleRadius = 0.35f;
        float customCapsuleHalfHeight = 0.75f;
        std::array<float, 3> defaultScale{ 1.0f, 1.0f, 1.0f };
        std::string defaultShaderPath{};
    };

    struct StaticMeshAssetStats
    {
        bool loaded = false;
        std::size_t submeshCount = 0;
        std::uint64_t vertexCount = 0;
        std::uint64_t triangleCount = 0;
        Bounds3f localBounds{};
        std::string error{};
    };

    struct SceneNodeState
    {
        SceneNodeKind kind = SceneNodeKind::EditorCamera;
        std::string name{};
        TransformState transform{};
        std::string assetPath{};
        MaterialState material{};
        LightState light{};
        SkyState sky{};
        NodeMobility mobility = NodeMobility::Static;
        PhysicsState physics{};
    };

    struct CameraState
    {
        std::array<float, 3> position{ 0.0f, 2.5f, -8.0f };
        float yawDegrees = 0.0f;
        float pitchDegrees = -2.0f;
        float moveSpeed = 7.5f;
        float lookSensitivity = 0.12f;
    };

    struct EditorUndoState
    {
        std::uint64_t sequence = 0;
        std::vector<SceneNodeState> sceneNodes{};
        std::vector<bool> selectedSceneNodes{};
        int selectedSceneNode = -1;
        int selectionPivotSceneNode = -1;
        CameraState camera{};
        std::vector<TransformState> playSessionTransformBackup{};
    };

    struct StaticMeshEditorUndoState
    {
        std::uint64_t sequence = 0;
        std::string assetPath{};
        MeshCollisionSettings settings{};
    };

    enum class AppMode
    {
        Launcher,
        Loading,
        Editor
    };

    enum class LauncherSection
    {
        Projects,
        CreateProject
    };

    enum class StatsDisplayMode
    {
        Fps = 0,
        Ms = 1,
        FpsAndMs = 2
    };

    enum class ViewportMode
    {
        Edit = 0,
        Play = 1
    };

    enum class GizmoMode
    {
        Translate = 0,
        Rotate = 1,
        Scale = 2
    };

    enum class GizmoAxis
    {
        None = 0,
        X = 1,
        Y = 2,
        Z = 3
    };

    const char* StatsDisplayModeLabel(StatsDisplayMode mode)
    {
        switch (mode)
        {
        case StatsDisplayMode::Fps:
            return "FPS";
        case StatsDisplayMode::Ms:
            return "ms";
        case StatsDisplayMode::FpsAndMs:
            return "FPS + ms";
        default:
            return "FPS";
        }
    }

    const char* ViewportModeLabel(ViewportMode mode)
    {
        switch (mode)
        {
        case ViewportMode::Edit:
            return "Edit";
        case ViewportMode::Play:
            return "Play";
        default:
            return "Edit";
        }
    }

    const char* SceneNodeKindLabel(SceneNodeKind kind)
    {
        switch (kind)
        {
        case SceneNodeKind::EditorCamera:
            return "Editor Camera";
        case SceneNodeKind::SceneCamera:
            return "Camera";
        case SceneNodeKind::PhysicsFloor:
            return "Static Body";
        case SceneNodeKind::DynamicBox:
        case SceneNodeKind::StaticBox:
            return "Cube";
        case SceneNodeKind::StaticMesh:
            return "Static Mesh";
        case SceneNodeKind::DirectionalLight:
            return "Directional Light";
        case SceneNodeKind::PointLight:
            return "Point Light";
        case SceneNodeKind::SkyAtmosphere:
            return "Sky Atmosphere";
        case SceneNodeKind::SkyLight:
            return "Sky Light";
        default:
            return "Runtime Object";
        }
    }

    const char* NodeMobilityLabel(NodeMobility mobility)
    {
        switch (mobility)
        {
        case NodeMobility::Static:
            return "Static";
        case NodeMobility::Movable:
            return "Movable";
        default:
            return "Static";
        }
    }

    bool IsMaterialMeshNodeKind(SceneNodeKind kind)
    {
        return kind == SceneNodeKind::PhysicsFloor
            || kind == SceneNodeKind::DynamicBox
            || kind == SceneNodeKind::StaticBox
            || kind == SceneNodeKind::StaticMesh;
    }

    bool IsPhysicsConfigurableNodeKind(SceneNodeKind kind)
    {
        return kind == SceneNodeKind::DynamicBox
            || kind == SceneNodeKind::StaticBox
            || kind == SceneNodeKind::StaticMesh;
    }

    const char* GizmoModeLabel(GizmoMode mode)
    {
        switch (mode)
        {
        case GizmoMode::Translate:
            return "Translate";
        case GizmoMode::Rotate:
            return "Rotate";
        case GizmoMode::Scale:
            return "Scale";
        default:
            return "Translate";
        }
    }

    Vec3f GizmoAxisVector(GizmoAxis axis)
    {
        switch (axis)
        {
        case GizmoAxis::X:
            return Vec3f{ 1.0f, 0.0f, 0.0f };
        case GizmoAxis::Y:
            return Vec3f{ 0.0f, 1.0f, 0.0f };
        case GizmoAxis::Z:
            return Vec3f{ 0.0f, 0.0f, 1.0f };
        default:
            return Vec3f{};
        }
    }

    float DistanceToSegmentSquared(const ImVec2& point, const ImVec2& start, const ImVec2& end)
    {
        const float dx = end.x - start.x;
        const float dy = end.y - start.y;
        const float lengthSquared = dx * dx + dy * dy;
        if (lengthSquared <= 0.0001f)
        {
            const float px = point.x - start.x;
            const float py = point.y - start.y;
            return px * px + py * py;
        }

        const float t = std::clamp(((point.x - start.x) * dx + (point.y - start.y) * dy) / lengthSquared, 0.0f, 1.0f);
        const float projectionX = start.x + dx * t;
        const float projectionY = start.y + dy * t;
        const float px = point.x - projectionX;
        const float py = point.y - projectionY;
        return px * px + py * py;
    }

    namespace PhysicsLayers
    {
        static constexpr ObjectLayer NON_MOVING = 0;
        static constexpr ObjectLayer MOVING = 1;
        static constexpr ObjectLayer NO_COLLISION = 2;
        static constexpr ObjectLayer NUM_LAYERS = 3;
    }

    class ObjectLayerPairFilterImpl final : public ObjectLayerPairFilter
    {
    public:
        bool ShouldCollide(ObjectLayer object1, ObjectLayer object2) const override
        {
            switch (object1)
            {
            case PhysicsLayers::NON_MOVING:
                return object2 == PhysicsLayers::MOVING;
            case PhysicsLayers::MOVING:
                return object2 != PhysicsLayers::NO_COLLISION;
            case PhysicsLayers::NO_COLLISION:
                return false;
            default:
                JPH_ASSERT(false);
                return false;
            }
        }
    };

    namespace BroadPhaseLayers
    {
        static constexpr BroadPhaseLayer NON_MOVING(0);
        static constexpr BroadPhaseLayer MOVING(1);
        static constexpr uint NUM_LAYERS(2);
    }

    class BPLayerInterfaceImpl final : public BroadPhaseLayerInterface
    {
    public:
        BPLayerInterfaceImpl()
        {
            mObjectToBroadPhase[PhysicsLayers::NON_MOVING] = BroadPhaseLayers::NON_MOVING;
            mObjectToBroadPhase[PhysicsLayers::MOVING] = BroadPhaseLayers::MOVING;
            mObjectToBroadPhase[PhysicsLayers::NO_COLLISION] = BroadPhaseLayers::MOVING;
        }

        uint GetNumBroadPhaseLayers() const override
        {
            return BroadPhaseLayers::NUM_LAYERS;
        }

        BroadPhaseLayer GetBroadPhaseLayer(ObjectLayer inLayer) const override
        {
            JPH_ASSERT(inLayer < PhysicsLayers::NUM_LAYERS);
            return mObjectToBroadPhase[inLayer];
        }

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
        const char* GetBroadPhaseLayerName(BroadPhaseLayer inLayer) const override
        {
            switch ((BroadPhaseLayer::Type)inLayer)
            {
            case (BroadPhaseLayer::Type)BroadPhaseLayers::NON_MOVING:
                return "NON_MOVING";
            case (BroadPhaseLayer::Type)BroadPhaseLayers::MOVING:
                return "MOVING";
            default:
                JPH_ASSERT(false);
                return "INVALID";
            }
        }
#endif

    private:
        BroadPhaseLayer mObjectToBroadPhase[PhysicsLayers::NUM_LAYERS];
    };

    class ObjectVsBroadPhaseLayerFilterImpl final : public ObjectVsBroadPhaseLayerFilter
    {
    public:
        bool ShouldCollide(ObjectLayer layer1, BroadPhaseLayer layer2) const override
        {
            switch (layer1)
            {
            case PhysicsLayers::NON_MOVING:
                return layer2 == BroadPhaseLayers::MOVING;
            case PhysicsLayers::MOVING:
                return true;
            case PhysicsLayers::NO_COLLISION:
                return false;
            default:
                JPH_ASSERT(false);
                return false;
            }
        }
    };

    class PhysicsWorld
    {
    public:
        void Initialize()
        {
            if (initialized_)
            {
                return;
            }

            RegisterDefaultAllocator();
            Trace = TraceImpl;
#ifdef JPH_ENABLE_ASSERTS
            AssertFailed = AssertFailedImpl;
#endif

            Factory::sInstance = new Factory();
            factoryCreated_ = true;
            RegisterTypes();
            typesRegistered_ = true;

            tempAllocator_ = std::make_unique<TempAllocatorImpl>(10 * 1024 * 1024);
            jobSystem_ = std::make_unique<JobSystemThreadPool>(
                cMaxPhysicsJobs,
                cMaxPhysicsBarriers,
                static_cast<int>(GetPhysicsThreadCount()));

            physicsSystem_.Init(
                kPhysicsMaxBodies,
                kPhysicsBodyMutexes,
                kPhysicsMaxBodyPairs,
                kPhysicsMaxContactConstraints,
                broadPhaseLayerInterface_,
                objectVsBroadPhaseLayerFilter_,
                objectLayerPairFilter_);

            physicsSystem_.OptimizeBroadPhase();
            initialized_ = true;
        }

        void Shutdown()
        {
            const bool needsCleanup = initialized_ || factoryCreated_ || typesRegistered_ || !sceneBodies_.empty();
            if (!needsCleanup)
            {
                return;
            }

            ClearSceneBodies();

            if (typesRegistered_)
            {
                UnregisterTypes();
                typesRegistered_ = false;
            }

            if (factoryCreated_)
            {
                delete Factory::sInstance;
                Factory::sInstance = nullptr;
                factoryCreated_ = false;
            }

            initialized_ = false;
        }

        void Step(float deltaSeconds)
        {
            if (!initialized_)
            {
                return;
            }

            accumulator_ += deltaSeconds;
            substepsThisFrame_ = 0;

            while (accumulator_ >= kPhysicsFixedDelta && substepsThisFrame_ < kPhysicsMaxSubsteps)
            {
                physicsSystem_.Update(kPhysicsFixedDelta, 1, tempAllocator_.get(), jobSystem_.get());
                accumulator_ -= kPhysicsFixedDelta;
                ++substepsThisFrame_;
            }
        }

        void RebuildSceneBodies(
            const std::vector<SceneNodeState>& sceneNodes,
            const std::filesystem::path& contentRoot,
            const std::unordered_map<std::string, MeshCollisionSettings>& meshCollisionSettings)
        {
            if (!initialized_)
            {
                return;
            }

            ClearSceneBodies();

            BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();
            for (std::size_t index = 0; index < sceneNodes.size(); ++index)
            {
                const SceneNodeState& node = sceneNodes[index];
                const MeshCollisionSettings meshCollision = MeshCollisionSettingsForNode(node, meshCollisionSettings);
                const bool hasStaticMeshCollision = node.kind == SceneNodeKind::StaticMesh
                    && !node.assetPath.empty()
                    && meshCollision.mode != MeshCollisionMode::None;
                const bool hasPrimitiveCubeCollision = node.kind == SceneNodeKind::DynamicBox
                    || node.kind == SceneNodeKind::StaticBox;
                const bool hasSimulatedBody = IsPhysicsConfigurableNodeKind(node.kind) && node.physics.simulate;
                if (!hasSimulatedBody && !hasStaticMeshCollision && !hasPrimitiveCubeCollision)
                {
                    continue;
                }

                ShapeRefC bodyShape = CreateSceneBodyShape(contentRoot, node, meshCollision);
                if (bodyShape == nullptr)
                {
                    continue;
                }

                const bool dynamicBody = hasSimulatedBody;
                ObjectLayer objectLayer = dynamicBody ? PhysicsLayers::MOVING : PhysicsLayers::NON_MOVING;
                if (node.kind == SceneNodeKind::StaticMesh
                    && dynamicBody
                    && meshCollision.mode == MeshCollisionMode::None)
                {
                    objectLayer = PhysicsLayers::NO_COLLISION;
                }

                BodyCreationSettings bodySettings(
                    bodyShape,
                    RVec3(node.transform.position[0], node.transform.position[1], node.transform.position[2]),
                    ToPhysicsRotation(node.transform.rotation),
                    dynamicBody ? EMotionType::Dynamic : EMotionType::Static,
                    objectLayer);

                bodySettings.mFriction = node.physics.friction;
                bodySettings.mRestitution = node.physics.restitution;
                if (dynamicBody)
                {
                    bodySettings.mLinearDamping = std::max(0.0f, node.physics.linearDamping);
                    bodySettings.mAngularDamping = std::max(0.0f, node.physics.angularDamping);
                    bodySettings.mOverrideMassProperties = EOverrideMassProperties::CalculateInertia;
                    bodySettings.mMassPropertiesOverride.mMass = std::max(0.001f, node.physics.mass);
                }

                const BodyID bodyId = bodyInterface.CreateAndAddBody(bodySettings, dynamicBody ? EActivation::Activate : EActivation::DontActivate);
                if (dynamicBody)
                {
                    bodyInterface.SetLinearAndAngularVelocity(bodyId, Vec3::sZero(), Vec3::sZero());
                }
                sceneBodies_.push_back(RuntimeSceneBody{ static_cast<int>(index), bodyId });
            }

            physicsSystem_.OptimizeBroadPhase();
            accumulator_ = 0.0f;
            substepsThisFrame_ = 0;
        }

        void ClearSceneBodies()
        {
            if (!initialized_ || sceneBodies_.empty())
            {
                sceneBodies_.clear();
                return;
            }

            BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();
            for (const RuntimeSceneBody& body : sceneBodies_)
            {
                bodyInterface.RemoveBody(body.bodyId);
                bodyInterface.DestroyBody(body.bodyId);
            }
            sceneBodies_.clear();
            accumulator_ = 0.0f;
            substepsThisFrame_ = 0;
        }

        bool TryGetSceneBodyTransform(int sceneNodeIndex, TransformState& outTransform) const
        {
            if (!initialized_)
            {
                return false;
            }

            const RuntimeSceneBody* body = FindSceneBody(sceneNodeIndex);
            if (body == nullptr)
            {
                return false;
            }

            const BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();
            const RVec3 position = bodyInterface.GetPosition(body->bodyId);
            const Vec3 rotationRadians = bodyInterface.GetRotation(body->bodyId).GetEulerAngles();
            outTransform.position =
            {
                static_cast<float>(position.GetX()),
                static_cast<float>(position.GetY()),
                static_cast<float>(position.GetZ())
            };
            outTransform.rotation =
            {
                RadiansToDegrees(rotationRadians.GetX()),
                RadiansToDegrees(rotationRadians.GetY()),
                RadiansToDegrees(rotationRadians.GetZ())
            };
            return true;
        }

        Vec3 GetSceneBodyVelocity(int sceneNodeIndex) const
        {
            if (!initialized_)
            {
                return Vec3::sZero();
            }

            const RuntimeSceneBody* body = FindSceneBody(sceneNodeIndex);
            return body != nullptr ? physicsSystem_.GetBodyInterface().GetLinearVelocity(body->bodyId) : Vec3::sZero();
        }

        void SetSceneBodyTransform(int sceneNodeIndex, const TransformState& transform)
        {
            if (!initialized_)
            {
                return;
            }

            const RuntimeSceneBody* body = FindSceneBody(sceneNodeIndex);
            if (body == nullptr)
            {
                return;
            }

            BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();
            bodyInterface.SetPositionAndRotation(
                body->bodyId,
                RVec3(transform.position[0], transform.position[1], transform.position[2]),
                ToPhysicsRotation(transform.rotation),
                EActivation::Activate);
            bodyInterface.SetLinearAndAngularVelocity(body->bodyId, Vec3::sZero(), Vec3::sZero());
        }

        void ApplySceneBodyPhysics(int sceneNodeIndex, const PhysicsState& physics)
        {
            if (!initialized_)
            {
                return;
            }

            const RuntimeSceneBody* body = FindSceneBody(sceneNodeIndex);
            if (body == nullptr)
            {
                return;
            }

            BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();
            bodyInterface.SetFriction(body->bodyId, physics.friction);
            bodyInterface.SetRestitution(body->bodyId, physics.restitution);

            BodyLockWrite lock(physicsSystem_.GetBodyLockInterface(), body->bodyId);
            if (lock.Succeeded())
            {
                Body& lockedBody = lock.GetBody();
                MotionProperties* motion = lockedBody.GetMotionPropertiesUnchecked();
                if (motion != nullptr)
                {
                    motion->SetLinearDamping(std::max(0.0f, physics.linearDamping));
                    motion->SetAngularDamping(std::max(0.0f, physics.angularDamping));
                    motion->ScaleToMass(std::max(0.001f, physics.mass));
                }
            }

            bodyInterface.ActivateBody(body->bodyId);
        }

        RVec3 GetDynamicBoxPosition() const
        {
            TransformState transform{};
            if (TryGetSceneBodyTransform(2, transform))
            {
                return RVec3(transform.position[0], transform.position[1], transform.position[2]);
            }
            return RVec3(0.0, 0.0, 0.0);
        }

        Vec3 GetDynamicBoxVelocity() const
        {
            return GetSceneBodyVelocity(2);
        }

        void SetDynamicBoxPosition(const Vec3f& position)
        {
            TransformState transform{};
            transform.position = { position.x, position.y, position.z };
            transform.rotation = { 0.0f, 0.0f, 0.0f };
            transform.scale = { 1.0f, 1.0f, 1.0f };
            SetSceneBodyTransform(2, transform);
        }

        bool IsInitialized() const
        {
            return initialized_;
        }

        int GetSubstepsThisFrame() const
        {
            return substepsThisFrame_;
        }

    private:
        struct RuntimeSceneBody
        {
            int sceneNodeIndex = -1;
            BodyID bodyId{};
        };

        static float DegreesToRadians(float degrees)
        {
            return degrees * kPhysicsPi / 180.0f;
        }

        static float RadiansToDegrees(float radians)
        {
            return radians * 180.0f / kPhysicsPi;
        }

        static Quat ToPhysicsRotation(const std::array<float, 3>& rotationDegrees)
        {
            return Quat::sEulerAngles(Vec3(
                DegreesToRadians(rotationDegrees[0]),
                DegreesToRadians(rotationDegrees[1]),
                DegreesToRadians(rotationDegrees[2])));
        }

        const RuntimeSceneBody* FindSceneBody(int sceneNodeIndex) const
        {
            const auto it = std::find_if(sceneBodies_.begin(), sceneBodies_.end(),
                [sceneNodeIndex](const RuntimeSceneBody& body)
                {
                    return body.sceneNodeIndex == sceneNodeIndex;
                });
            return it != sceneBodies_.end() ? &(*it) : nullptr;
        }

        static std::string MeshCollisionKey(const std::string& assetPath)
        {
            return ToLowerAsciiCopy(std::filesystem::path(assetPath).lexically_normal().generic_string());
        }

        static MeshCollisionSettings MeshCollisionSettingsForNode(
            const SceneNodeState& node,
            const std::unordered_map<std::string, MeshCollisionSettings>& meshCollisionSettings)
        {
            if (node.kind != SceneNodeKind::StaticMesh || node.assetPath.empty())
            {
                return {};
            }

            const auto it = meshCollisionSettings.find(MeshCollisionKey(node.assetPath));
            return it != meshCollisionSettings.end() ? it->second : MeshCollisionSettings{};
        }

        static ShapeRefC CreateBoxShapeRef(const Vec3& halfExtent)
        {
            BoxShapeSettings settings(halfExtent);
            ShapeSettings::ShapeResult result = settings.Create();
            return result.HasError() ? ShapeRefC{} : result.Get();
        }

        static ShapeRefC CreateSphereShapeRef(float radius)
        {
            SphereShapeSettings settings(std::max(0.025f, radius));
            ShapeSettings::ShapeResult result = settings.Create();
            return result.HasError() ? ShapeRefC{} : result.Get();
        }

        static ShapeRefC CreateCapsuleShapeRef(float halfHeight, float radius)
        {
            CapsuleShapeSettings settings(std::max(0.0f, halfHeight), std::max(0.025f, radius));
            ShapeSettings::ShapeResult result = settings.Create();
            return result.HasError() ? ShapeRefC{} : result.Get();
        }

        static ShapeRefC CreateTransformedShapeRef(const ShapeRefC& shape, const Vec3& center, const Quat& rotation)
        {
            if (shape == nullptr)
            {
                return {};
            }

            if (std::abs(center.GetX()) < 0.0001f &&
                std::abs(center.GetY()) < 0.0001f &&
                std::abs(center.GetZ()) < 0.0001f &&
                std::abs(rotation.GetX()) < 0.0001f &&
                std::abs(rotation.GetY()) < 0.0001f &&
                std::abs(rotation.GetZ()) < 0.0001f &&
                std::abs(rotation.GetW() - 1.0f) < 0.0001f)
            {
                return shape;
            }

            RotatedTranslatedShapeSettings transformedSettings(center, rotation, shape.GetPtr());
            ShapeSettings::ShapeResult result = transformedSettings.Create();
            return result.HasError() ? ShapeRefC{} : result.Get();
        }

        static ShapeRefC CreateTranslatedBoxShapeRef(const Vec3& halfExtent, const Vec3& center)
        {
            ShapeRefC boxShape = CreateBoxShapeRef(halfExtent);
            return CreateTransformedShapeRef(boxShape, center, Quat::sIdentity());
        }

        static Vec3 ScaledBoxHalfExtent(const Bounds3f& bounds, const TransformState& transform)
        {
            const float sizeX = bounds.valid ? std::max(0.05f, bounds.max.x - bounds.min.x) : 1.0f;
            const float sizeY = bounds.valid ? std::max(0.05f, bounds.max.y - bounds.min.y) : 1.0f;
            const float sizeZ = bounds.valid ? std::max(0.05f, bounds.max.z - bounds.min.z) : 1.0f;
            return Vec3(
                std::max(0.025f, sizeX * std::abs(transform.scale[0]) * 0.5f),
                std::max(0.025f, sizeY * std::abs(transform.scale[1]) * 0.5f),
                std::max(0.025f, sizeZ * std::abs(transform.scale[2]) * 0.5f));
        }

        static Vec3 ScaledBoxCenter(const Bounds3f& bounds, const TransformState& transform)
        {
            if (!bounds.valid)
            {
                return Vec3::sZero();
            }

            return Vec3(
                ((bounds.min.x + bounds.max.x) * 0.5f) * transform.scale[0],
                ((bounds.min.y + bounds.max.y) * 0.5f) * transform.scale[1],
                ((bounds.min.z + bounds.max.z) * 0.5f) * transform.scale[2]);
        }

        static ShapeRefC CreateStaticMeshBoxShape(
            const std::filesystem::path& meshPath,
            const SceneNodeState& node,
            const MeshCollisionSettings& settings)
        {
            if (settings.mode == MeshCollisionMode::CustomBox)
            {
                const Vec3 halfExtent(
                    std::max(0.025f, settings.customBoxHalfExtent[0] * std::abs(node.transform.scale[0])),
                    std::max(0.025f, settings.customBoxHalfExtent[1] * std::abs(node.transform.scale[1])),
                    std::max(0.025f, settings.customBoxHalfExtent[2] * std::abs(node.transform.scale[2])));
                const Vec3 center(
                    settings.customBoxCenter[0] * node.transform.scale[0],
                    settings.customBoxCenter[1] * node.transform.scale[1],
                    settings.customBoxCenter[2] * node.transform.scale[2]);
                return CreateTransformedShapeRef(CreateBoxShapeRef(halfExtent), center, ToPhysicsRotation(settings.customShapeRotation));
            }

            if (settings.mode == MeshCollisionMode::CustomSphere)
            {
                const float instanceScale = std::max({
                    std::abs(node.transform.scale[0]),
                    std::abs(node.transform.scale[1]),
                    std::abs(node.transform.scale[2]) });
                const Vec3 center(
                    settings.customBoxCenter[0] * node.transform.scale[0],
                    settings.customBoxCenter[1] * node.transform.scale[1],
                    settings.customBoxCenter[2] * node.transform.scale[2]);
                return CreateTransformedShapeRef(
                    CreateSphereShapeRef(settings.customSphereRadius * instanceScale),
                    center,
                    ToPhysicsRotation(settings.customShapeRotation));
            }

            if (settings.mode == MeshCollisionMode::CustomCapsule)
            {
                const float radiusScale = std::max(std::abs(node.transform.scale[0]), std::abs(node.transform.scale[2]));
                const float heightScale = std::abs(node.transform.scale[1]);
                const Vec3 center(
                    settings.customBoxCenter[0] * node.transform.scale[0],
                    settings.customBoxCenter[1] * node.transform.scale[1],
                    settings.customBoxCenter[2] * node.transform.scale[2]);
                return CreateTransformedShapeRef(
                    CreateCapsuleShapeRef(settings.customCapsuleHalfHeight * heightScale, settings.customCapsuleRadius * radiusScale),
                    center,
                    ToPhysicsRotation(settings.customShapeRotation));
            }

            Bounds3f bounds{};
            Neo::Assets::ImportedModel importedModel;
            std::string errorMessage;
            if (Neo::Assets::LoadModel(meshPath, importedModel, errorMessage))
            {
                for (const Neo::Assets::ImportedSubmesh& submesh : importedModel.submeshes)
                {
                    for (const Neo::Assets::ImportedVertex& vertex : submesh.vertices)
                    {
                        ExpandBounds(bounds, Vec3f{ vertex.position[0], vertex.position[1], vertex.position[2] });
                    }
                }
            }

            return CreateTranslatedBoxShapeRef(ScaledBoxHalfExtent(bounds, node.transform), ScaledBoxCenter(bounds, node.transform));
        }

        static ShapeRefC CreateStaticMeshComplexShape(const std::filesystem::path& meshPath, const SceneNodeState& node)
        {
            Neo::Assets::ImportedModel importedModel;
            std::string errorMessage;
            if (!Neo::Assets::LoadModel(meshPath, importedModel, errorMessage))
            {
                return {};
            }

            MeshShapeSettings meshSettings;
            for (const Neo::Assets::ImportedSubmesh& submesh : importedModel.submeshes)
            {
                if (submesh.vertices.empty() || submesh.indices.size() < 3)
                {
                    continue;
                }

                const uint32 baseVertex = static_cast<uint32>(meshSettings.mTriangleVertices.size());
                meshSettings.mTriangleVertices.reserve(meshSettings.mTriangleVertices.size() + submesh.vertices.size());
                for (const Neo::Assets::ImportedVertex& vertex : submesh.vertices)
                {
                    const Vec3 position(
                        vertex.position[0] * node.transform.scale[0],
                        vertex.position[1] * node.transform.scale[1],
                        vertex.position[2] * node.transform.scale[2]);
                    Float3 storedPosition{};
                    position.StoreFloat3(&storedPosition);
                    meshSettings.mTriangleVertices.push_back(storedPosition);
                }

                meshSettings.mIndexedTriangles.reserve(meshSettings.mIndexedTriangles.size() + submesh.indices.size() / 3);
                for (std::size_t triangle = 0; triangle + 2 < submesh.indices.size(); triangle += 3)
                {
                    meshSettings.mIndexedTriangles.emplace_back(
                        baseVertex + submesh.indices[triangle + 0],
                        baseVertex + submesh.indices[triangle + 1],
                        baseVertex + submesh.indices[triangle + 2],
                        0);
                }
            }

            if (meshSettings.mTriangleVertices.empty() || meshSettings.mIndexedTriangles.empty())
            {
                return {};
            }

            meshSettings.mBuildQuality = MeshShapeSettings::EBuildQuality::FavorBuildSpeed;
            ShapeSettings::ShapeResult result = meshSettings.Create();
            return result.HasError() ? ShapeRefC{} : result.Get();
        }

        static ShapeRefC CreateSceneBodyShape(
            const std::filesystem::path& contentRoot,
            const SceneNodeState& node,
            const MeshCollisionSettings& meshCollision)
        {
            if (node.kind == SceneNodeKind::StaticMesh && !node.assetPath.empty())
            {
                if (meshCollision.mode == MeshCollisionMode::None && !node.physics.simulate)
                {
                    return {};
                }

                const std::filesystem::path meshPath = ResolveRuntimeMeshPath(contentRoot, node.assetPath);
                if (meshCollision.mode == MeshCollisionMode::ComplexMesh && !node.physics.simulate)
                {
                    ShapeRefC complexShape = CreateStaticMeshComplexShape(meshPath, node);
                    if (complexShape != nullptr)
                    {
                        return complexShape;
                    }
                }

                return CreateStaticMeshBoxShape(meshPath, node, meshCollision);
            }

            return CreateBoxShapeRef(Vec3(
                std::max(0.025f, std::abs(node.transform.scale[0]) * 0.5f),
                std::max(0.025f, std::abs(node.transform.scale[1]) * 0.5f),
                std::max(0.025f, std::abs(node.transform.scale[2]) * 0.5f)));
        }

        BPLayerInterfaceImpl broadPhaseLayerInterface_;
        ObjectVsBroadPhaseLayerFilterImpl objectVsBroadPhaseLayerFilter_;
        ObjectLayerPairFilterImpl objectLayerPairFilter_;
        PhysicsSystem physicsSystem_;
        std::unique_ptr<TempAllocatorImpl> tempAllocator_;
        std::unique_ptr<JobSystemThreadPool> jobSystem_;
        bool initialized_ = false;
        bool factoryCreated_ = false;
        bool typesRegistered_ = false;
        std::vector<RuntimeSceneBody> sceneBodies_{};
        float accumulator_ = 0.0f;
        int substepsThisFrame_ = 0;
    };

    class Dx12Renderer
    {
    public:
        struct DescriptorAllocator
        {
            void Initialize(ID3D12DescriptorHeap* heap, UINT descriptorSize, UINT capacity)
            {
                heap_ = heap;
                descriptorSize_ = descriptorSize;
                allocated_.assign(capacity, false);
                freeList_.clear();
                freeList_.reserve(capacity);
                for (UINT index = capacity; index > 0; --index)
                {
                    freeList_.push_back(index - 1);
                }
            }

            void Allocate(D3D12_CPU_DESCRIPTOR_HANDLE* outCpu, D3D12_GPU_DESCRIPTOR_HANDLE* outGpu)
            {
                if (freeList_.empty())
                {
                    throw std::runtime_error("SRV descriptor heap is full.");
                }

                const UINT index = freeList_.back();
                freeList_.pop_back();
                allocated_[index] = true;
                *outCpu = heap_->GetCPUDescriptorHandleForHeapStart();
                *outGpu = heap_->GetGPUDescriptorHandleForHeapStart();
                outCpu->ptr += static_cast<SIZE_T>(index) * static_cast<SIZE_T>(descriptorSize_);
                outGpu->ptr += static_cast<UINT64>(index) * static_cast<UINT64>(descriptorSize_);
            }

            void Free(D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle)
            {
                if (heap_ == nullptr || descriptorSize_ == 0)
                {
                    return;
                }

                const D3D12_CPU_DESCRIPTOR_HANDLE heapStart = heap_->GetCPUDescriptorHandleForHeapStart();
                if (cpuHandle.ptr < heapStart.ptr)
                {
                    return;
                }

                const SIZE_T offset = cpuHandle.ptr - heapStart.ptr;
                const UINT index = static_cast<UINT>(offset / descriptorSize_);
                if (index < allocated_.size() && allocated_[index])
                {
                    allocated_[index] = false;
                    freeList_.push_back(index);
                }
            }

            UINT DescriptorSize() const
            {
                return descriptorSize_;
            }

        private:
            ID3D12DescriptorHeap* heap_ = nullptr;
            UINT descriptorSize_ = 0;
            std::vector<bool> allocated_{};
            std::vector<UINT> freeList_{};
        };

        struct TextureView
        {
            D3D12_GPU_DESCRIPTOR_HANDLE handle{};
        };

        struct DdsTextureData
        {
            struct Mip
            {
                std::vector<std::uint8_t> blocks{};
                UINT width = 0;
                UINT height = 0;
            };

            std::vector<Mip> mips{};
            UINT width = 0;
            UINT height = 0;
            DXGI_FORMAT format = DXGI_FORMAT_BC1_UNORM;
        };

        struct GpuMeshVertex
        {
            std::array<float, 3> position{};
            std::array<float, 3> normal{};
            std::array<float, 4> tangent{};
            std::array<float, 2> uv{};
        };
        static_assert(sizeof(GpuMeshVertex) == sizeof(Neo::Assets::ImportedVertex));

        struct GpuSubmesh
        {
            ComPtr<ID3D12Resource> vertexBuffer;
            ComPtr<ID3D12Resource> indexBuffer;
            D3D12_VERTEX_BUFFER_VIEW vertexBufferView{};
            D3D12_INDEX_BUFFER_VIEW indexBufferView{};
            UINT indexCount = 0;
            std::size_t materialIndex = 0;
            Bounds3f localBounds{};
        };

        struct CpuPickSubmesh
        {
            std::vector<Vec3f> positions{};
            std::vector<std::uint32_t> indices{};
            Bounds3f localBounds{};
        };

        struct CachedMeshMaterial
        {
            std::filesystem::path baseColorTexture{};
            std::filesystem::path normalTexture{};
            std::filesystem::path metallicTexture{};
            std::filesystem::path roughnessTexture{};
            std::filesystem::path specularTexture{};
        };

        struct MeshCacheEntry
        {
            std::filesystem::path absolutePath{};
            std::filesystem::file_time_type lastWriteTime{};
            std::vector<CachedMeshMaterial> materials{};
            std::vector<GpuSubmesh> submeshes{};
            std::vector<CpuPickSubmesh> pickSubmeshes{};
            std::vector<Vec3f> selectionOutlinePoints{};
            Bounds3f localBounds{};
            std::string error{};
            std::uint64_t lastValidatedFrame = 0;
            bool loaded = false;
            bool hasTimestamp = false;
        };

        struct TextureCacheEntry
        {
            std::filesystem::path absolutePath{};
            std::filesystem::file_time_type lastWriteTime{};
            ComPtr<ID3D12Resource> resource;
            D3D12_CPU_DESCRIPTOR_HANDLE srvCpu{};
            D3D12_GPU_DESCRIPTOR_HANDLE srvGpu{};
            UINT width = 0;
            UINT height = 0;
            UINT mipCount = 0;
            DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
            UINT arraySlice = 0;
            std::size_t arrayBatchIndex = std::numeric_limits<std::size_t>::max();
            std::uint64_t estimatedBytes = 0;
            std::uint64_t lastUsedFrame = 0;
            std::uint64_t lastUsedTickMs = 0;
            std::uint64_t lastValidatedFrame = 0;
            bool descriptorAllocated = false;
            bool arrayAllocated = false;
            bool loaded = false;
            bool hasTimestamp = false;
            bool dirty = true;
            bool srgb = false;
            std::string error{};
        };

        struct TextureArrayBatch
        {
            UINT width = 0;
            UINT height = 0;
            UINT mipCount = 0;
            UINT capacity = 0;
            DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
            std::string key{};
            ComPtr<ID3D12Resource> resource;
            std::vector<UINT> freeSlices{};
            std::vector<bool> freeSliceMask{};
            UINT liveSliceCount = 0;
        };

        struct TextureUploadRing
        {
            ComPtr<ID3D12Resource> resource;
            std::uint8_t* mapped = nullptr;
            UINT64 capacity = 0;
            UINT64 offset = 0;
        };

        struct ShaderTextureOverrideCacheEntry
        {
            std::filesystem::path resolvedPath{};
            std::filesystem::file_time_type directoryWriteTime{};
            bool hasDirectoryTimestamp = false;
            bool found = false;
            std::uint64_t lastValidatedFrame = 0;
        };

        struct ShaderCacheEntry
        {
            std::filesystem::path absolutePath{};
            std::filesystem::file_time_type lastWriteTime{};
            ComPtr<ID3D12PipelineState> pipelineState;
            std::string error{};
            bool compiled = false;
            bool hasTimestamp = false;
            bool dirty = true;
            std::uint64_t lastValidatedFrame = 0;
        };

        struct CompiledShader
        {
            ComPtr<IDxcBlob> bytecode;
            ComPtr<ID3D12ShaderReflection> reflection;
            D3D12_SHADER_DESC reflectionDesc{};
            std::string sourceName{};
        };

        struct SceneFrameConstants
        {
            float viewProj[16]{};
            float cameraPosition[4]{};
        };

        struct ObjectConstants
        {
            float model[16]{};
            float normalMatrix[16]{};
            std::array<std::uint32_t, 8> textureDescriptorIndices{};
        };

        struct DirectionalLightGpu
        {
            float direction[4]{};
            float colorIntensity[4]{};
            float tuning[4]{};
            float sun[4]{};
        };

        struct PointLightGpu
        {
            float positionRange[4]{};
            float colorIntensity[4]{};
            float tuning[4]{};
        };

        struct LightingConstants
        {
            float inverseViewProj[16]{};
            float cameraPosition[4]{};
            float skyZenith[4]{};
            float skyHorizon[4]{};
            float skyGround[4]{};
            float skyLight[4]{};
            float skyLightGround[4]{};
            float atmosphereParams[4]{};
            DirectionalLightGpu directionalLights[kMaxDirectionalLights]{};
            PointLightGpu pointLights[kMaxPointLights]{};
            float lightCounts[4]{};
        };

        struct GeometryDrawItem
        {
            ID3D12PipelineState* pipelineState = nullptr;
            const GpuSubmesh* submesh = nullptr;
            std::size_t sceneNodeIndex = 0;
            D3D12_GPU_DESCRIPTOR_HANDLE baseColorSrv{};
            D3D12_GPU_DESCRIPTOR_HANDLE normalSrv{};
            D3D12_GPU_DESCRIPTOR_HANDLE metallicSrv{};
            D3D12_GPU_DESCRIPTOR_HANDLE roughnessSrv{};
            D3D12_GPU_DESCRIPTOR_HANDLE specularSrv{};
            ObjectConstants constants{};
        };

        void Initialize(HWND hwnd, UINT width, UINT height)
        {
            if (initialized_)
            {
                return;
            }

            hwnd_ = hwnd;
            width_ = width;
            height_ = height;

#if defined(_DEBUG)
            {
                ComPtr<ID3D12Debug> debugController;
                if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController))))
                {
                    debugController->EnableDebugLayer();
                }
            }
#endif

            UINT factoryFlags = 0;
#if defined(_DEBUG)
            factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
#endif

            ThrowIfFailed(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&factory_)), "Failed to create DXGI factory.");

            CreateDevice();
            CreateCommandObjects();
            CreateSwapChain();
            CreateRenderTargets();
            CreateImGui();
            CreateScenePipelines();

            initialized_ = true;
        }

        void Shutdown()
        {
            if (commandQueue_ && fence_ && fenceEvent_)
            {
                WaitForGpu();
            }

            if (imguiDx12Initialized_)
            {
                ImGui_ImplDX12_Shutdown();
                imguiDx12Initialized_ = false;
            }

            if (imguiWin32Initialized_)
            {
                ImGui_ImplWin32_Shutdown();
                imguiWin32Initialized_ = false;
            }

            if (imguiContextCreated_)
            {
                ImGui::DestroyContext();
                imguiContextCreated_ = false;
            }

            if (fenceEvent_ != nullptr)
            {
                CloseHandle(fenceEvent_);
                fenceEvent_ = nullptr;
            }

            for (auto& renderTarget : renderTargets_)
            {
                renderTarget.Reset();
            }

            for (auto& uploads : frameUploadGarbage_)
            {
                uploads.clear();
            }
            for (TextureUploadRing& ring : textureArrayUploadRings_)
            {
                if (ring.resource != nullptr && ring.mapped != nullptr)
                {
                    ring.resource->Unmap(0, nullptr);
                }
                ring = TextureUploadRing{};
            }
            meshCache_.clear();
            textureCache_.clear();
            textureArrayBatches_.clear();
            textureArrayBatchLookup_.clear();
            shaderTextureOverrideCache_.clear();
            shaderCache_.clear();
            cubeMesh_ = GpuSubmesh{};
            defaultWhiteTexture_.Reset();
            defaultBlackTexture_.Reset();
            defaultNormalTexture_.Reset();
            sceneGBufferAlbedoTexture_.Reset();
            sceneGBufferNormalTexture_.Reset();
            sceneGBufferMaterialTexture_.Reset();
            sceneFrameConstantBuffer_.Reset();
            sceneObjectConstantBuffer_.Reset();
            sceneLightingConstantBuffer_.Reset();
            wicFactory_.Reset();
            if (rendererComInitialized_)
            {
                CoUninitialize();
                rendererComInitialized_ = false;
            }

            cachedGeometryDrawItems_.clear();
            cachedGeometryDrawItemsEpoch_ = std::numeric_limits<std::uint64_t>::max();
            cachedGeometryDrawItemsValid_ = false;
            cachedGeometryNodeStates_.clear();
            cachedSceneDependencyEpoch_ = 0;
            cachedGridLineScratch_.clear();
            cachedSceneLineScratch_.clear();
            cachedSceneOverlayLineScratch_.clear();
            cachedLineScratchNodes_.clear();
            cachedLineScratchSelection_.clear();
            cachedLineScratchEpoch_ = std::numeric_limits<std::uint64_t>::max();
            cachedInverseViewProjValid_ = false;
            initialized_ = false;
        }

        void HandleResize(UINT width, UINT height)
        {
            if (!initialized_ || width == 0 || height == 0)
            {
                width_ = width;
                height_ = height;
                return;
            }

            width_ = width;
            height_ = height;

            WaitForGpu();

            for (auto& renderTarget : renderTargets_)
            {
                renderTarget.Reset();
            }

            DXGI_SWAP_CHAIN_DESC swapChainDesc{};
            ThrowIfFailed(swapChain_->GetDesc(&swapChainDesc), "Failed to read swap chain description.");
            ThrowIfFailed(
                swapChain_->ResizeBuffers(
                    kFrameCount,
                    width_,
                    height_,
                    swapChainDesc.BufferDesc.Format,
                    swapChainDesc.Flags),
                "Failed to resize swap chain.");

            frameIndex_ = swapChain_->GetCurrentBackBufferIndex();
            CreateRenderTargets();
        }

        bool CanRender() const
        {
            return initialized_ && width_ > 0 && height_ > 0;
        }

        bool HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            return ImGui::GetCurrentContext() != nullptr
                && ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam) != 0;
        }

        void BeginFrame()
        {
            WaitForCurrentFrame();
            frameUploadGarbage_[frameIndex_].clear();
            textureArrayUploadRings_[frameIndex_].offset = 0;

            ThrowIfFailed(commandAllocators_[frameIndex_]->Reset(), "Failed to reset command allocator.");
            ThrowIfFailed(commandList_->Reset(commandAllocators_[frameIndex_].Get(), nullptr), "Failed to reset command list.");

            const D3D12_RESOURCE_BARRIER barrierToRenderTarget = TransitionBarrier(
                renderTargets_[frameIndex_].Get(),
                D3D12_RESOURCE_STATE_PRESENT,
                D3D12_RESOURCE_STATE_RENDER_TARGET);
            commandList_->ResourceBarrier(1, &barrierToRenderTarget);

            BindCurrentBackBuffer();

            const D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = GetCurrentRtvHandle();
            commandList_->ClearRenderTargetView(rtvHandle, clearColor_.data(), 0, nullptr);

            ImGui_ImplWin32_NewFrame();
            ImGui_ImplDX12_NewFrame();
            ImGui::NewFrame();
        }

        void EndFrame()
        {
            ImGui::Render();
            // The viewport scene pass renders into an offscreen target, so we must
            // re-bind the swap-chain backbuffer before submitting ImGui.
            BindCurrentBackBuffer();
            ID3D12DescriptorHeap* descriptorHeaps[] = { srvHeap_.Get() };
            commandList_->SetDescriptorHeaps(1, descriptorHeaps);
            ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), commandList_.Get());

            const D3D12_RESOURCE_BARRIER barrierToPresent = TransitionBarrier(
                renderTargets_[frameIndex_].Get(),
                D3D12_RESOURCE_STATE_RENDER_TARGET,
                D3D12_RESOURCE_STATE_PRESENT);
            commandList_->ResourceBarrier(1, &barrierToPresent);

            ThrowIfFailed(commandList_->Close(), "Failed to close command list.");

            ID3D12CommandList* commandLists[] = { commandList_.Get() };
            commandQueue_->ExecuteCommandLists(1, commandLists);

            const UINT presentFlags = allowTearing_ ? DXGI_PRESENT_ALLOW_TEARING : 0;
            ThrowIfFailed(swapChain_->Present(0, presentFlags), "Failed to present frame.");

            const UINT64 fenceValue = nextFenceValue_++;
            ThrowIfFailed(commandQueue_->Signal(fence_.Get(), fenceValue), "Failed to signal fence.");
            fenceValues_[frameIndex_] = fenceValue;

            frameIndex_ = swapChain_->GetCurrentBackBufferIndex();
        }

        ImTextureID SceneTextureId() const noexcept
        {
            return sceneTextureId_;
        }

        bool TryGetMeshLocalBounds(const std::filesystem::path& contentRoot, const std::string& assetPath, Bounds3f& outBounds) const
        {
            const std::filesystem::path resolvedPath = ResolveRuntimeMeshPath(contentRoot, assetPath);
            if (resolvedPath.empty())
            {
                return false;
            }

            const auto it = meshCache_.find(NormalizeAssetKey(resolvedPath));
            if (it == meshCache_.end() || !it->second.loaded || !it->second.localBounds.valid)
            {
                return false;
            }

            outBounds = it->second.localBounds;
            return true;
        }

        bool TryRaycastMesh(
            const std::filesystem::path& contentRoot,
            const std::string& assetPath,
            const Vec3f& rayOriginLocal,
            const Vec3f& rayDirectionLocal,
            Vec3f& outHitLocal)
        {
            const std::filesystem::path resolvedPath = ResolveRuntimeMeshPath(contentRoot, assetPath);
            if (resolvedPath.empty())
            {
                return false;
            }

            EnsureMeshLoaded(resolvedPath);
            const auto it = meshCache_.find(NormalizeAssetKey(resolvedPath));
            if (it == meshCache_.end() || !it->second.loaded || it->second.pickSubmeshes.empty())
            {
                return false;
            }

            const MeshCacheEntry& entry = it->second;
            float meshBoundsDistance = 0.0f;
            if (entry.localBounds.valid && !RayIntersectsBounds(rayOriginLocal, rayDirectionLocal, entry.localBounds, meshBoundsDistance))
            {
                return false;
            }

            bool hit = false;
            float bestDistance = FLT_MAX;
            for (const CpuPickSubmesh& submesh : entry.pickSubmeshes)
            {
                float submeshBoundsDistance = 0.0f;
                if (submesh.localBounds.valid
                    && !RayIntersectsBounds(rayOriginLocal, rayDirectionLocal, submesh.localBounds, submeshBoundsDistance))
                {
                    continue;
                }

                for (std::size_t index = 0; index + 2 < submesh.indices.size(); index += 3)
                {
                    const std::uint32_t i0 = submesh.indices[index + 0];
                    const std::uint32_t i1 = submesh.indices[index + 1];
                    const std::uint32_t i2 = submesh.indices[index + 2];
                    if (i0 >= submesh.positions.size() || i1 >= submesh.positions.size() || i2 >= submesh.positions.size())
                    {
                        continue;
                    }

                    float triangleDistance = 0.0f;
                    if (RayIntersectsTriangle(
                        rayOriginLocal,
                        rayDirectionLocal,
                        submesh.positions[i0],
                        submesh.positions[i1],
                        submesh.positions[i2],
                        triangleDistance)
                        && triangleDistance < bestDistance)
                    {
                        bestDistance = triangleDistance;
                        hit = true;
                    }
                }
            }

            if (!hit)
            {
                return false;
            }

            outHitLocal = rayOriginLocal + rayDirectionLocal * bestDistance;
            return true;
        }

        bool TryGetMeshSelectionOutlinePoints(
            const std::filesystem::path& contentRoot,
            const std::string& assetPath,
            const std::vector<Vec3f>*& outPoints) const
        {
            outPoints = nullptr;
            const std::filesystem::path resolvedPath = ResolveRuntimeMeshPath(contentRoot, assetPath);
            if (resolvedPath.empty())
            {
                return false;
            }

            const auto it = meshCache_.find(NormalizeAssetKey(resolvedPath));
            if (it == meshCache_.end() || !it->second.loaded || it->second.selectionOutlinePoints.empty())
            {
                return false;
            }

            outPoints = &it->second.selectionOutlinePoints;
            return true;
        }

        bool TryGetStaticMeshStats(const std::filesystem::path& contentRoot, const std::string& assetPath, StaticMeshAssetStats& outStats)
        {
            const std::filesystem::path resolvedPath = ResolveRuntimeMeshPath(contentRoot, assetPath);
            if (resolvedPath.empty())
            {
                return false;
            }

            EnsureMeshLoaded(resolvedPath);
            const auto it = meshCache_.find(NormalizeAssetKey(resolvedPath));
            if (it == meshCache_.end())
            {
                return false;
            }

            const MeshCacheEntry& entry = it->second;
            outStats = {};
            outStats.loaded = entry.loaded;
            outStats.submeshCount = entry.submeshes.size();
            outStats.localBounds = entry.localBounds;
            outStats.error = entry.error;
            for (const GpuSubmesh& submesh : entry.submeshes)
            {
                outStats.triangleCount += submesh.indexCount / 3u;
                if (submesh.vertexBufferView.StrideInBytes > 0)
                {
                    outStats.vertexCount += submesh.vertexBufferView.SizeInBytes / submesh.vertexBufferView.StrideInBytes;
                }
            }
            return entry.loaded;
        }

        std::size_t PrecompileMaterialShaders(const std::filesystem::path& contentRoot, const std::vector<SceneNodeState>& sceneNodes)
        {
            std::vector<std::filesystem::path> shaderPaths;

            for (const SceneNodeState& node : sceneNodes)
            {
                if (IsMaterialMeshNodeKind(node.kind) && !node.material.shaderPath.empty())
                {
                    shaderPaths.push_back(ResolveProjectAssetPath(contentRoot, node.material.shaderPath));
                }
            }

            std::error_code ec;
            if (!contentRoot.empty() && std::filesystem::exists(contentRoot, ec) && !ec)
            {
                for (std::filesystem::recursive_directory_iterator it(contentRoot, std::filesystem::directory_options::skip_permission_denied, ec), end;
                    it != end && !ec;
                    it.increment(ec))
                {
                    if (ec)
                    {
                        break;
                    }

                    const std::filesystem::directory_entry& entry = *it;
                    if (!entry.is_regular_file(ec) || ec)
                    {
                        ec.clear();
                        continue;
                    }

                    if (ToLowerAsciiCopy(entry.path().extension().generic_string()) == ".hlsl")
                    {
                        shaderPaths.push_back(entry.path().lexically_normal());
                    }
                }
            }

            std::sort(shaderPaths.begin(), shaderPaths.end());
            shaderPaths.erase(std::unique(shaderPaths.begin(), shaderPaths.end()), shaderPaths.end());

            std::size_t compiledCount = 0;
            for (const std::filesystem::path& shaderPath : shaderPaths)
            {
                if (shaderPath.empty())
                {
                    continue;
                }

                ResolveGeometryPipeline(contentRoot, shaderPath.generic_string());
                ++compiledCount;
            }

            return compiledCount;
        }

        void RenderScene(
            const std::vector<SceneNodeState>& sceneNodes,
            const std::vector<bool>& selectedSceneNodes,
            const CameraState& camera,
            const PhysicsWorld& physics,
            const std::filesystem::path& contentRoot,
            ViewportMode viewportMode,
            GizmoMode gizmoMode,
            int selectedSceneNode,
            GizmoAxis gizmoAxisHighlight,
            const ImVec2& viewportPos,
            const ImVec2& viewportSize)
        {
            (void)viewportPos;
            (void)gizmoMode;
            (void)selectedSceneNode;
            (void)gizmoAxisHighlight;

            BeginTextureStreamingFrame();
            EnsureSceneResources(std::max(1u, static_cast<UINT>(viewportSize.x)), std::max(1u, static_cast<UINT>(viewportSize.y)));
            EnsureDefaultTextures();
            EnsureBuiltInMeshes();
            constexpr std::uint64_t kIdleSceneAssetRefreshIntervalMs = 1000u;
            // Only refresh assets when actual asset dependencies changed (new shader compiled,
            // texture invalidated, viewport resized) OR on the periodic hot-reload timer.
            // Camera/transform changes do NOT require re-running EnsureSceneAssets — doing so
            // was causing EnsureTextureLoaded, ResolveGeometryPipeline, and
            // ResolveShaderTextureOverride (all of which involve filesystem syscalls) to fire
            // on every frame while the camera was moving or any scene field differed.
            const bool shouldRefreshSceneAssets = (cachedSceneDependencyEpoch_ != sceneDependencyEpoch_)
                || textureStreamingTickMs_ >= nextSceneAssetRefreshTickMs_;
            if (shouldRefreshSceneAssets)
            {
                EnsureSceneAssets(sceneNodes, contentRoot);
                cachedSceneDependencyEpoch_ = sceneDependencyEpoch_;
                nextSceneAssetRefreshTickMs_ = textureStreamingTickMs_ + kIdleSceneAssetRefreshIntervalMs;
            }

            if (sceneWidth_ == 0
                || sceneHeight_ == 0
                || sceneColorTexture_ == nullptr
                || sceneDepthTexture_ == nullptr
                || sceneGBufferAlbedoTexture_ == nullptr
                || sceneGBufferNormalTexture_ == nullptr
                || sceneGBufferMaterialTexture_ == nullptr)
            {
                return;
            }

            const Vec3f cameraPosition{ camera.position[0], camera.position[1], camera.position[2] };
            const Vec3f cameraForward = GetCameraForward(camera.yawDegrees, camera.pitchDegrees);
            const Vec3f cameraTarget = cameraPosition + cameraForward;
            const Mat4f viewMatrix = LookAtLH(cameraPosition, cameraTarget, Vec3f{ 0.0f, 1.0f, 0.0f });
            const Mat4f projectionMatrix = PerspectiveFovLH(65.0f, static_cast<float>(sceneWidth_) / static_cast<float>(sceneHeight_), 0.1f, 500.0f);
            const Mat4f viewProj = Multiply(projectionMatrix, viewMatrix);
            const bool inverseViewProjDirty = !cachedInverseViewProjValid_
                || cachedInverseViewProjCameraPosition_ != camera.position
                || cachedInverseViewProjYaw_ != camera.yawDegrees
                || cachedInverseViewProjPitch_ != camera.pitchDegrees
                || cachedInverseViewProjWidth_ != sceneWidth_
                || cachedInverseViewProjHeight_ != sceneHeight_;
            if (inverseViewProjDirty)
            {
                cachedInverseViewProj_ = InverseMatrix(viewProj);
                cachedInverseViewProjCameraPosition_ = camera.position;
                cachedInverseViewProjYaw_ = camera.yawDegrees;
                cachedInverseViewProjPitch_ = camera.pitchDegrees;
                cachedInverseViewProjWidth_ = sceneWidth_;
                cachedInverseViewProjHeight_ = sceneHeight_;
                cachedInverseViewProjValid_ = true;
            }

            const std::array<float, 4> gridColor = MakeColor(0.18f, 0.24f, 0.30f, 0.95f);
            const std::array<float, 4> gridMajorColor = MakeColor(0.34f, 0.44f, 0.56f, 1.0f);
            const std::array<float, 4> axisXColor = MakeColor(0.95f, 0.30f, 0.25f, 1.0f);
            const std::array<float, 4> axisYColor = MakeColor(0.25f, 0.92f, 0.35f, 1.0f);
            const std::array<float, 4> axisZColor = MakeColor(0.28f, 0.55f, 0.98f, 1.0f);
            const std::array<float, 4> floorColor = MakeColor(0.27f, 0.31f, 0.36f, 1.0f);
            const std::array<float, 4> floorSelectedColor = MakeColor(0.30f, 0.42f, 0.50f, 1.0f);
            const std::array<float, 4> boxColor = MakeColor(0.94f, 0.62f, 0.28f, 1.0f);
            const std::array<float, 4> boxSelectedColor = MakeColor(0.32f, 0.74f, 0.94f, 1.0f);
            const std::array<float, 4> cameraColor = MakeColor(0.68f, 0.82f, 1.0f, 1.0f);
            const std::array<float, 4> selectionColor = MakeColor(0.46f, 0.86f, 1.0f, 1.0f);
            const std::array<float, 4> directionalLightColor = MakeColor(1.0f, 0.95f, 0.72f, 1.0f);
            const std::array<float, 4> pointLightColor = MakeColor(1.0f, 0.78f, 0.42f, 1.0f);

            auto nodeDisplayTransform = [&](std::size_t index, const SceneNodeState& node) -> TransformState
                {
                    TransformState transform = node.transform;
                    if (IsPhysicsConfigurableNodeKind(node.kind) && node.physics.simulate && viewportMode == ViewportMode::Play)
                    {
                        TransformState physicsTransform = transform;
                        if (physics.TryGetSceneBodyTransform(static_cast<int>(index), physicsTransform))
                        {
                            transform.position = physicsTransform.position;
                            transform.rotation = physicsTransform.rotation;
                        }
                    }
                    return transform;
                };

            bool lineScratchValid = !cachedSceneLineScratch_.empty()
                && (cachedLineScratchEpoch_ == sceneDependencyEpoch_)
                && (cachedLineScratchViewportMode_ == viewportMode)
                && (viewportMode != ViewportMode::Play)
                && (cachedLineScratchNodes_.size() == sceneNodes.size())
                && (cachedLineScratchSelection_ == selectedSceneNodes);

            if (lineScratchValid)
            {
                for (std::size_t ci = 0; ci < sceneNodes.size(); ++ci)
                {
                    const CachedLineSceneNodeState& c = cachedLineScratchNodes_[ci];
                    const SceneNodeState& n = sceneNodes[ci];
                    if (c.kind != n.kind)
                    {
                        lineScratchValid = false;
                        break;
                    }

                    if (n.kind == SceneNodeKind::EditorCamera)
                    {
                        continue;
                    }

                    if (c.transform.position != n.transform.position
                        || c.transform.rotation != n.transform.rotation
                        || c.transform.scale != n.transform.scale
                        || c.assetPath != n.assetPath
                        || c.lightRange != n.light.range)
                    {
                        lineScratchValid = false;
                        break;
                    }
                }
            }

            if (!lineScratchValid)
            {
                sceneLineScratch_.clear();
                sceneOverlayLineScratch_.clear();
            }

            // Keep material/pipeline descriptors cached across transform-only edits.
            // Those edits, including Play-mode physics motion, only require
            // object constants to be recomputed.
            bool drawItemsValid = cachedGeometryDrawItemsValid_
                && (cachedGeometryDrawItemsEpoch_ == sceneDependencyEpoch_)
                && (cachedGeometryNodeStates_.size() == sceneNodes.size());
            bool objectConstantsDirty = !drawItemsValid;

            if (drawItemsValid)
            {
                for (std::size_t ci = 0; ci < sceneNodes.size(); ++ci)
                {
                    // EditorCamera never produces geometry draw items; its transform
                    // changes every frame during camera movement (SyncCameraNodeFromCameraState),
                    // so including it would invalidate the cache on every camera frame.
                    if (sceneNodes[ci].kind == SceneNodeKind::EditorCamera)
                    {
                        continue;
                    }

                    const CachedGeometryNodeState& c = cachedGeometryNodeStates_[ci];
                    const SceneNodeState& n = sceneNodes[ci];
                    if (c.kind != n.kind)
                    {
                        drawItemsValid = false;
                        objectConstantsDirty = true;
                        break;
                    }

                    if (!IsMaterialMeshNodeKind(n.kind))
                    {
                        continue;
                    }

                    if (c.shaderPath != n.material.shaderPath
                        || c.assetPath != n.assetPath
                        || c.baseColorTexture != n.material.baseColorTexture
                        || c.normalTexture != n.material.normalTexture
                        || c.metallicTexture != n.material.metallicTexture
                        || c.roughnessTexture != n.material.roughnessTexture
                        || c.specularTexture != n.material.specularTexture)
                    {
                        drawItemsValid = false;
                        objectConstantsDirty = true;
                        break;
                    }

                    if (c.transform.position != n.transform.position
                        || c.transform.rotation != n.transform.rotation
                        || c.transform.scale != n.transform.scale)
                    {
                        objectConstantsDirty = true;
                    }
                }
            }

            if (!drawItemsValid)
            {
                cachedGeometryDrawItems_.clear();
                cachedGeometryDrawItems_.reserve(sceneNodes.size() * 4);
                cachedGeometryDrawItemsValid_ = false;
            }

            LightingConstants lightingConstants{};
            ToColumnMajorMatrix(cachedInverseViewProj_, lightingConstants.inverseViewProj);
            lightingConstants.cameraPosition[0] = cameraPosition.x;
            lightingConstants.cameraPosition[1] = cameraPosition.y;
            lightingConstants.cameraPosition[2] = cameraPosition.z;
            lightingConstants.cameraPosition[3] = 1.0f;
            lightingConstants.skyZenith[0] = 0.18f;
            lightingConstants.skyZenith[1] = 0.39f;
            lightingConstants.skyZenith[2] = 0.92f;
            lightingConstants.skyZenith[3] = 0.0f;
            lightingConstants.skyHorizon[0] = 0.70f;
            lightingConstants.skyHorizon[1] = 0.84f;
            lightingConstants.skyHorizon[2] = 1.0f;
            lightingConstants.skyHorizon[3] = 1.0f;
            lightingConstants.skyGround[0] = 0.015f;
            lightingConstants.skyGround[1] = 0.018f;
            lightingConstants.skyGround[2] = 0.022f;
            lightingConstants.skyGround[3] = 1.0f;
            lightingConstants.skyLight[3] = 0.0f;
            lightingConstants.skyLightGround[0] = 0.025f;
            lightingConstants.skyLightGround[1] = 0.025f;
            lightingConstants.skyLightGround[2] = 0.03f;
            lightingConstants.skyLightGround[3] = 1.0f;
            lightingConstants.atmosphereParams[0] = 1.25f;
            lightingConstants.atmosphereParams[1] = 0.35f;
            lightingConstants.atmosphereParams[2] = 0.0f;
            lightingConstants.atmosphereParams[3] = 0.0f;

            UINT directionalLightCount = 0;
            UINT pointLightCount = 0;
            bool hasSkyAtmosphere = false;

            auto addDirectionalLight = [&](const SceneNodeState& node, const TransformState& transform)
                {
                    if (directionalLightCount >= kMaxDirectionalLights)
                    {
                        return;
                    }

                    const Vec3f direction = Normalize(TransformVector(Vec3f{ 0.0f, 0.0f, 1.0f }, ComposeRotationMatrix(transform.rotation)));
                    DirectionalLightGpu& light = lightingConstants.directionalLights[directionalLightCount++];
                    light.direction[0] = -direction.x;
                    light.direction[1] = -direction.y;
                    light.direction[2] = -direction.z;
                    light.direction[3] = 0.0f;
                    light.colorIntensity[0] = node.light.color[0];
                    light.colorIntensity[1] = node.light.color[1];
                    light.colorIntensity[2] = node.light.color[2];
                    light.colorIntensity[3] = std::max(node.light.intensity, 0.0f);
                    light.tuning[0] = std::max(node.light.sourceRadius, 0.0f);
                    light.tuning[1] = std::max(node.light.falloff, 0.01f);
                    light.tuning[2] = std::max(node.light.diffuseStrength, 0.0f);
                    light.tuning[3] = std::max(node.light.specularStrength, 0.0f);
                    light.sun[0] = std::max(node.light.sunIntensity, 0.0f);
                    light.sun[1] = std::clamp(node.light.sunSize, 0.001f, 0.12f);
                    light.sun[2] = 0.0f;
                    light.sun[3] = 0.0f;
                };

            auto addPointLight = [&](const SceneNodeState& node, const TransformState& transform)
                {
                    if (pointLightCount >= kMaxPointLights)
                    {
                        return;
                    }

                    PointLightGpu& light = lightingConstants.pointLights[pointLightCount++];
                    light.positionRange[0] = transform.position[0];
                    light.positionRange[1] = transform.position[1];
                    light.positionRange[2] = transform.position[2];
                    light.positionRange[3] = std::max(node.light.range, 0.1f);
                    light.colorIntensity[0] = node.light.color[0];
                    light.colorIntensity[1] = node.light.color[1];
                    light.colorIntensity[2] = node.light.color[2];
                    light.colorIntensity[3] = std::max(node.light.intensity, 0.0f);
                    light.tuning[0] = std::max(node.light.sourceRadius, 0.01f);
                    light.tuning[1] = std::max(node.light.falloff, 0.01f);
                    light.tuning[2] = std::max(node.light.diffuseStrength, 0.0f);
                    light.tuning[3] = std::max(node.light.specularStrength, 0.0f);
                };

            auto makeObjectConstants = [&](const TransformState& transform)
                {
                    ObjectConstants constants{};
                    ToColumnMajorMatrix(ComposeTransform(transform), constants.model);
                    ToColumnMajorMatrix(ComposeNormalTransform(transform), constants.normalMatrix);
                    return constants;
                };

            constexpr int kGridExtent = 48;
            constexpr int kGridStep = 1;
            constexpr float kGridHeight = 0.015f;
            if (!lineScratchValid)
            {
                if (cachedGridLineScratch_.empty())
                {
                    cachedGridLineScratch_.reserve(400);
                    for (int x = -kGridExtent; x <= kGridExtent; x += kGridStep)
                    {
                        const std::array<float, 4>& lineColor = (x % 5 == 0) ? gridMajorColor : gridColor;
                        AppendLine(cachedGridLineScratch_, Vec3f{ static_cast<float>(x), kGridHeight, static_cast<float>(-kGridExtent) }, Vec3f{ static_cast<float>(x), kGridHeight, static_cast<float>(kGridExtent) }, viewProj, lineColor);
                    }
                    for (int z = -kGridExtent; z <= kGridExtent; z += kGridStep)
                    {
                        const std::array<float, 4>& lineColor = (z % 5 == 0) ? gridMajorColor : gridColor;
                        AppendLine(cachedGridLineScratch_, Vec3f{ static_cast<float>(-kGridExtent), kGridHeight, static_cast<float>(z) }, Vec3f{ static_cast<float>(kGridExtent), kGridHeight, static_cast<float>(z) }, viewProj, lineColor);
                    }

                    AppendLine(cachedGridLineScratch_, Vec3f{ -4.0f, kGridHeight, 0.0f }, Vec3f{ 4.0f, kGridHeight, 0.0f }, viewProj, axisXColor);
                    AppendLine(cachedGridLineScratch_, Vec3f{ 0.0f, 0.0f, 0.0f }, Vec3f{ 0.0f, 4.0f, 0.0f }, viewProj, axisYColor);
                    AppendLine(cachedGridLineScratch_, Vec3f{ 0.0f, kGridHeight, -4.0f }, Vec3f{ 0.0f, kGridHeight, 4.0f }, viewProj, axisZColor);
                }
                sceneLineScratch_.insert(sceneLineScratch_.end(), cachedGridLineScratch_.begin(), cachedGridLineScratch_.end());
            }

            for (std::size_t i = 0; i < sceneNodes.size(); ++i)
            {
                const SceneNodeState& node = sceneNodes[i];
                const bool selected = i < selectedSceneNodes.size() ? selectedSceneNodes[i] : false;
                TransformState renderTransform{};
                Mat4f modelMatrix{};
                bool renderTransformReady = false;
                bool modelMatrixReady = false;
                auto getRenderTransform = [&]() -> const TransformState&
                    {
                        if (!renderTransformReady)
                        {
                            renderTransform = nodeDisplayTransform(i, node);
                            renderTransformReady = true;
                        }
                        return renderTransform;
                    };
                auto getModelMatrix = [&]() -> const Mat4f&
                    {
                        if (!modelMatrixReady)
                        {
                            modelMatrix = ComposeTransform(getRenderTransform());
                            modelMatrixReady = true;
                        }
                        return modelMatrix;
                    };

                switch (node.kind)
                {
                case SceneNodeKind::PhysicsFloor:
                {
                    if (!drawItemsValid)
                    {
                        ID3D12PipelineState* geometryPipeline = ResolveGeometryPipeline(contentRoot, node.material.shaderPath);
                        GeometryDrawItem drawItem{};
                        drawItem.pipelineState = geometryPipeline != nullptr ? geometryPipeline : defaultGeometryPso_.Get();
                        drawItem.submesh = &cubeMesh_;
                        drawItem.sceneNodeIndex = i;
                        drawItem.baseColorSrv = ResolveNodeTexture(contentRoot, {}, nullptr, node.material, TextureSemantic::BaseColor, true);
                        drawItem.normalSrv = ResolveNodeTexture(contentRoot, {}, nullptr, node.material, TextureSemantic::Normal, false);
                        drawItem.metallicSrv = ResolveNodeTexture(contentRoot, {}, nullptr, node.material, TextureSemantic::Metallic, false);
                        drawItem.roughnessSrv = ResolveNodeTexture(contentRoot, {}, nullptr, node.material, TextureSemantic::Roughness, false);
                        drawItem.specularSrv = ResolveNodeTexture(contentRoot, {}, nullptr, node.material, TextureSemantic::Specular, false);
                        if (drawItem.baseColorSrv.ptr == 0) { drawItem.baseColorSrv = defaultWhiteTextureSrv_; }
                        if (drawItem.normalSrv.ptr == 0) { drawItem.normalSrv = defaultNormalTextureSrv_; }
                        if (drawItem.metallicSrv.ptr == 0) { drawItem.metallicSrv = defaultBlackTextureSrv_; }
                        if (drawItem.roughnessSrv.ptr == 0) { drawItem.roughnessSrv = defaultWhiteTextureSrv_; }
                        if (drawItem.specularSrv.ptr == 0) { drawItem.specularSrv = defaultWhiteTextureSrv_; }
                        drawItem.constants = makeObjectConstants(getRenderTransform());
                        cachedGeometryDrawItems_.push_back(drawItem);
                    }
                    if (selected && !lineScratchValid)
                    {
                        AppendWireBounds(sceneLineScratch_, cubeMeshBounds_, getModelMatrix(), viewProj, selectionColor);
                    }
                    break;
                }

                case SceneNodeKind::DynamicBox:
                {
                    if (!drawItemsValid)
                    {
                        ID3D12PipelineState* geometryPipeline = ResolveGeometryPipeline(contentRoot, node.material.shaderPath);
                        GeometryDrawItem drawItem{};
                        drawItem.pipelineState = geometryPipeline != nullptr ? geometryPipeline : defaultGeometryPso_.Get();
                        drawItem.submesh = &cubeMesh_;
                        drawItem.sceneNodeIndex = i;
                        drawItem.baseColorSrv = ResolveNodeTexture(contentRoot, {}, nullptr, node.material, TextureSemantic::BaseColor, true);
                        drawItem.normalSrv = ResolveNodeTexture(contentRoot, {}, nullptr, node.material, TextureSemantic::Normal, false);
                        drawItem.metallicSrv = ResolveNodeTexture(contentRoot, {}, nullptr, node.material, TextureSemantic::Metallic, false);
                        drawItem.roughnessSrv = ResolveNodeTexture(contentRoot, {}, nullptr, node.material, TextureSemantic::Roughness, false);
                        drawItem.specularSrv = ResolveNodeTexture(contentRoot, {}, nullptr, node.material, TextureSemantic::Specular, false);
                        if (drawItem.baseColorSrv.ptr == 0) { drawItem.baseColorSrv = defaultWhiteTextureSrv_; }
                        if (drawItem.normalSrv.ptr == 0) { drawItem.normalSrv = defaultNormalTextureSrv_; }
                        if (drawItem.metallicSrv.ptr == 0) { drawItem.metallicSrv = defaultBlackTextureSrv_; }
                        if (drawItem.roughnessSrv.ptr == 0) { drawItem.roughnessSrv = defaultWhiteTextureSrv_; }
                        if (drawItem.specularSrv.ptr == 0) { drawItem.specularSrv = defaultWhiteTextureSrv_; }
                        drawItem.constants = makeObjectConstants(getRenderTransform());
                        cachedGeometryDrawItems_.push_back(drawItem);
                    }
                    if (selected && !lineScratchValid)
                    {
                        AppendWireBounds(sceneLineScratch_, cubeMeshBounds_, getModelMatrix(), viewProj, BrightenColor(boxSelectedColor, 1.15f));
                    }
                    break;
                }

                case SceneNodeKind::StaticBox:
                {
                    if (!drawItemsValid)
                    {
                        ID3D12PipelineState* geometryPipeline = ResolveGeometryPipeline(contentRoot, node.material.shaderPath);
                        GeometryDrawItem drawItem{};
                        drawItem.pipelineState = geometryPipeline != nullptr ? geometryPipeline : defaultGeometryPso_.Get();
                        drawItem.submesh = &cubeMesh_;
                        drawItem.sceneNodeIndex = i;
                        drawItem.baseColorSrv = ResolveNodeTexture(contentRoot, {}, nullptr, node.material, TextureSemantic::BaseColor, true);
                        drawItem.normalSrv = ResolveNodeTexture(contentRoot, {}, nullptr, node.material, TextureSemantic::Normal, false);
                        drawItem.metallicSrv = ResolveNodeTexture(contentRoot, {}, nullptr, node.material, TextureSemantic::Metallic, false);
                        drawItem.roughnessSrv = ResolveNodeTexture(contentRoot, {}, nullptr, node.material, TextureSemantic::Roughness, false);
                        drawItem.specularSrv = ResolveNodeTexture(contentRoot, {}, nullptr, node.material, TextureSemantic::Specular, false);
                        if (drawItem.baseColorSrv.ptr == 0) { drawItem.baseColorSrv = defaultWhiteTextureSrv_; }
                        if (drawItem.normalSrv.ptr == 0) { drawItem.normalSrv = defaultNormalTextureSrv_; }
                        if (drawItem.metallicSrv.ptr == 0) { drawItem.metallicSrv = defaultBlackTextureSrv_; }
                        if (drawItem.roughnessSrv.ptr == 0) { drawItem.roughnessSrv = defaultWhiteTextureSrv_; }
                        if (drawItem.specularSrv.ptr == 0) { drawItem.specularSrv = defaultWhiteTextureSrv_; }
                        drawItem.constants = makeObjectConstants(getRenderTransform());
                        cachedGeometryDrawItems_.push_back(drawItem);
                    }
                    if (selected && !lineScratchValid)
                    {
                        AppendWireBounds(sceneLineScratch_, cubeMeshBounds_, getModelMatrix(), viewProj, selectionColor);
                    }
                    break;
                }

                case SceneNodeKind::StaticMesh:
                {
                    const bool needsMeshEntry = !drawItemsValid || (selected && !lineScratchValid);
                    if (needsMeshEntry)
                    {
                        const std::filesystem::path meshPath = ResolveRuntimeMeshPath(contentRoot, node.assetPath);
                        EnsureMeshLoaded(meshPath);
                        MeshCacheEntry* meshEntry = FindMeshCacheEntry(meshPath);
                        if (meshEntry != nullptr && meshEntry->loaded)
                        {
                            if (!drawItemsValid)
                            {
                                ID3D12PipelineState* geometryPipeline = ResolveGeometryPipeline(contentRoot, node.material.shaderPath);
                                if (geometryPipeline == nullptr)
                                {
                                    geometryPipeline = defaultGeometryPso_.Get();
                                }

                                for (const GpuSubmesh& submesh : meshEntry->submeshes)
                                {
                                    const CachedMeshMaterial* meshMaterial = nullptr;
                                    if (submesh.materialIndex < meshEntry->materials.size())
                                    {
                                        meshMaterial = &meshEntry->materials[submesh.materialIndex];
                                    }

                                    GeometryDrawItem drawItem{};
                                    drawItem.pipelineState = geometryPipeline;
                                    drawItem.submesh = &submesh;
                                    drawItem.sceneNodeIndex = i;
                                    drawItem.baseColorSrv = ResolveNodeTexture(contentRoot, meshPath, meshMaterial, node.material, TextureSemantic::BaseColor, true);
                                    drawItem.normalSrv = ResolveNodeTexture(contentRoot, meshPath, meshMaterial, node.material, TextureSemantic::Normal, false);
                                    drawItem.metallicSrv = ResolveNodeTexture(contentRoot, meshPath, meshMaterial, node.material, TextureSemantic::Metallic, false);
                                    drawItem.roughnessSrv = ResolveNodeTexture(contentRoot, meshPath, meshMaterial, node.material, TextureSemantic::Roughness, false);
                                    drawItem.specularSrv = ResolveNodeTexture(contentRoot, meshPath, meshMaterial, node.material, TextureSemantic::Specular, false);

                                    drawItem.constants = makeObjectConstants(getRenderTransform());
                                    cachedGeometryDrawItems_.push_back(drawItem);
                                }
                            }
                        }
                    }
                    break;
                }

                case SceneNodeKind::SceneCamera:
                    if (!lineScratchValid)
                    {
                        AppendCameraGlyph(sceneLineScratch_, getRenderTransform(), viewProj, selected ? selectionColor : cameraColor);
                    }
                    break;

                case SceneNodeKind::DirectionalLight:
                    addDirectionalLight(node, getRenderTransform());
                    if (!lineScratchValid)
                    {
                        AppendDirectionalLightGlyph(sceneLineScratch_, getRenderTransform(), viewProj, selected ? selectionColor : directionalLightColor);
                    }
                    break;

                case SceneNodeKind::PointLight:
                    addPointLight(node, getRenderTransform());
                    if (!lineScratchValid)
                    {
                        AppendPointLightGlyph(sceneLineScratch_, getRenderTransform(), node.light.range, viewProj, selected ? selectionColor : pointLightColor);
                    }
                    break;

                case SceneNodeKind::SkyAtmosphere:
                    lightingConstants.skyZenith[0] = node.light.color[0];
                    lightingConstants.skyZenith[1] = node.light.color[1];
                    lightingConstants.skyZenith[2] = node.light.color[2];
                    lightingConstants.skyZenith[3] = std::max(node.light.intensity, 0.0f);
                    lightingConstants.skyHorizon[0] = node.sky.horizonColor[0];
                    lightingConstants.skyHorizon[1] = node.sky.horizonColor[1];
                    lightingConstants.skyHorizon[2] = node.sky.horizonColor[2];
                    lightingConstants.skyHorizon[3] = 1.0f;
                    lightingConstants.skyGround[0] = node.sky.groundColor[0];
                    lightingConstants.skyGround[1] = node.sky.groundColor[1];
                    lightingConstants.skyGround[2] = node.sky.groundColor[2];
                    lightingConstants.skyGround[3] = 1.0f;
                    lightingConstants.atmosphereParams[0] = std::max(node.sky.density, 0.01f);
                    lightingConstants.atmosphereParams[1] = std::max(node.sky.haze, 0.0f);
                    lightingConstants.atmosphereParams[2] = 0.0f;
                    lightingConstants.atmosphereParams[3] = 0.0f;
                    hasSkyAtmosphere = lightingConstants.skyZenith[3] > 0.0f;
                    if (!lineScratchValid)
                    {
                        AppendDirectionalLightGlyph(sceneLineScratch_, getRenderTransform(), viewProj, selected ? selectionColor : MakeColor(0.40f, 0.66f, 1.0f, 1.0f));
                    }
                    break;

                case SceneNodeKind::SkyLight:
                    lightingConstants.skyLight[0] = node.light.color[0];
                    lightingConstants.skyLight[1] = node.light.color[1];
                    lightingConstants.skyLight[2] = node.light.color[2];
                    lightingConstants.skyLight[3] = std::max(node.light.intensity, 0.0f);
                    lightingConstants.skyLightGround[0] = node.sky.groundColor[0];
                    lightingConstants.skyLightGround[1] = node.sky.groundColor[1];
                    lightingConstants.skyLightGround[2] = node.sky.groundColor[2];
                    lightingConstants.skyLightGround[3] = std::max(node.light.diffuseStrength, 0.0f);
                    if (!lineScratchValid)
                    {
                        AppendPointLightGlyph(sceneLineScratch_, getRenderTransform(), 8.0f, viewProj, selected ? selectionColor : MakeColor(0.55f, 0.78f, 1.0f));
                    }
                    break;

                default:
                    break;
                }
            }

            if (!lineScratchValid)
            {
                cachedSceneLineScratch_ = sceneLineScratch_;
                cachedSceneOverlayLineScratch_ = sceneOverlayLineScratch_;
                cachedLineScratchNodes_.resize(sceneNodes.size());
                for (std::size_t index = 0; index < sceneNodes.size(); ++index)
                {
                    cachedLineScratchNodes_[index].kind = sceneNodes[index].kind;
                    cachedLineScratchNodes_[index].transform = sceneNodes[index].transform;
                    cachedLineScratchNodes_[index].assetPath = sceneNodes[index].assetPath;
                    cachedLineScratchNodes_[index].lightRange = sceneNodes[index].light.range;
                }
                cachedLineScratchSelection_ = selectedSceneNodes;
                cachedLineScratchEpoch_ = sceneDependencyEpoch_;
                cachedLineScratchViewportMode_ = viewportMode;
            }

            if (drawItemsValid && objectConstantsDirty)
            {
                for (GeometryDrawItem& drawItem : cachedGeometryDrawItems_)
                {
                    if (drawItem.sceneNodeIndex >= sceneNodes.size())
                    {
                        continue;
                    }

                    drawItem.constants = makeObjectConstants(nodeDisplayTransform(drawItem.sceneNodeIndex, sceneNodes[drawItem.sceneNodeIndex]));
                }
                UpdateCachedGeometryNodeTransforms(sceneNodes);
            }

            if (!drawItemsValid)
            {
                cachedGeometryDrawItemsEpoch_ = sceneDependencyEpoch_;
                cachedGeometryDrawItemsValid_ = true;
                UpdateCachedGeometryNodeState(sceneNodes);
            }

            const std::vector<GeometryDrawItem>& geometryDrawItems = cachedGeometryDrawItems_;
            const std::vector<SceneVertex>& sceneLines = lineScratchValid ? cachedSceneLineScratch_ : sceneLineScratch_;
            const std::vector<SceneVertex>& sceneOverlayLines = lineScratchValid ? cachedSceneOverlayLineScratch_ : sceneOverlayLineScratch_;

            const UINT lineVertexCount = static_cast<UINT>(sceneLines.size());
            const UINT overlayLineVertexCount = static_cast<UINT>(sceneOverlayLines.size());

            if (lineVertexCount > sceneLineVertexCapacity_)
            {
                ResizeSceneVertexBuffer(sceneLineVertexBuffer_, sceneLineMapped_, sceneLineVertexCapacity_, lineVertexCount);
            }
            if (overlayLineVertexCount > sceneOverlayLineVertexCapacity_)
            {
                ResizeSceneVertexBuffer(sceneOverlayLineVertexBuffer_, sceneOverlayLineMapped_, sceneOverlayLineVertexCapacity_, overlayLineVertexCount);
            }

            if (!lineScratchValid && lineVertexCount > 0)
            {
                std::memcpy(sceneLineMapped_, sceneLines.data(), static_cast<std::size_t>(lineVertexCount) * sizeof(SceneVertex));
            }
            if (!lineScratchValid && overlayLineVertexCount > 0)
            {
                std::memcpy(sceneOverlayLineMapped_, sceneOverlayLines.data(), static_cast<std::size_t>(overlayLineVertexCount) * sizeof(SceneVertex));
            }

            sceneLineVbv_.BufferLocation = sceneLineVertexBuffer_->GetGPUVirtualAddress();
            sceneLineVbv_.StrideInBytes = sizeof(SceneVertex);
            sceneLineVbv_.SizeInBytes = lineVertexCount * static_cast<UINT>(sizeof(SceneVertex));

            sceneOverlayLineVbv_.BufferLocation = sceneOverlayLineVertexBuffer_->GetGPUVirtualAddress();
            sceneOverlayLineVbv_.StrideInBytes = sizeof(SceneVertex);
            sceneOverlayLineVbv_.SizeInBytes = overlayLineVertexCount * static_cast<UINT>(sizeof(SceneVertex));

            lightingConstants.lightCounts[0] = static_cast<float>(directionalLightCount);
            lightingConstants.lightCounts[1] = static_cast<float>(pointLightCount);
            lightingConstants.lightCounts[2] = hasSkyAtmosphere ? 1.0f : 0.0f;

            SceneFrameConstants sceneFrameConstants{};
            ToColumnMajorMatrix(viewProj, sceneFrameConstants.viewProj);
            sceneFrameConstants.cameraPosition[0] = cameraPosition.x;
            sceneFrameConstants.cameraPosition[1] = cameraPosition.y;
            sceneFrameConstants.cameraPosition[2] = cameraPosition.z;
            sceneFrameConstants.cameraPosition[3] = 1.0f;

            EnsureConstantBufferCapacity(sceneFrameConstantBuffer_, sceneFrameConstantBufferMapped_, sceneFrameConstantBufferCapacity_, AlignConstantBufferSize(sizeof(SceneFrameConstants)));
            EnsureConstantBufferCapacity(sceneLightingConstantBuffer_, sceneLightingConstantBufferMapped_, sceneLightingConstantBufferCapacity_, AlignConstantBufferSize(sizeof(LightingConstants)));
            const UINT objectStride = AlignConstantBufferSize(sizeof(ObjectConstants));
            const UINT objectCapacityBytes = std::max<UINT>(1u, static_cast<UINT>(geometryDrawItems.size())) * objectStride;
            const bool objectConstantBufferRecreated = EnsureConstantBufferCapacity(sceneObjectConstantBuffer_, sceneObjectConstantBufferMapped_, sceneObjectConstantBufferCapacity_, objectCapacityBytes);

            std::memcpy(sceneFrameConstantBufferMapped_, &sceneFrameConstants, sizeof(sceneFrameConstants));
            std::memcpy(sceneLightingConstantBufferMapped_, &lightingConstants, sizeof(lightingConstants));

            const D3D12_GPU_VIRTUAL_ADDRESS objectBufferBaseAddress = sceneObjectConstantBuffer_->GetGPUVirtualAddress();
            const UINT defaultWhiteIndex = SceneSrvDescriptorIndex(defaultWhiteTextureSrv_);
            const UINT defaultBlackIndex = SceneSrvDescriptorIndex(defaultBlackTextureSrv_);
            const UINT defaultNormalIndex = SceneSrvDescriptorIndex(defaultNormalTextureSrv_);
            if (!drawItemsValid || objectConstantsDirty || objectConstantBufferRecreated)
            {
                for (std::size_t drawIndex = 0; drawIndex < geometryDrawItems.size(); ++drawIndex)
                {
                    const GeometryDrawItem& drawItem = geometryDrawItems[drawIndex];
                    ObjectConstants uploadConstants = drawItem.constants;
                    uploadConstants.textureDescriptorIndices[0] = drawItem.baseColorSrv.ptr != 0 ? SceneSrvDescriptorIndex(drawItem.baseColorSrv) : defaultWhiteIndex;
                    uploadConstants.textureDescriptorIndices[1] = drawItem.normalSrv.ptr != 0 ? SceneSrvDescriptorIndex(drawItem.normalSrv) : defaultNormalIndex;
                    uploadConstants.textureDescriptorIndices[2] = drawItem.metallicSrv.ptr != 0 ? SceneSrvDescriptorIndex(drawItem.metallicSrv) : defaultBlackIndex;
                    uploadConstants.textureDescriptorIndices[3] = drawItem.roughnessSrv.ptr != 0 ? SceneSrvDescriptorIndex(drawItem.roughnessSrv) : defaultWhiteIndex;
                    uploadConstants.textureDescriptorIndices[4] = drawItem.specularSrv.ptr != 0 ? SceneSrvDescriptorIndex(drawItem.specularSrv) : defaultWhiteIndex;
                    std::memcpy(
                        sceneObjectConstantBufferMapped_ + static_cast<std::size_t>(drawIndex) * objectStride,
                        &uploadConstants,
                        sizeof(ObjectConstants));
                }
            }

            D3D12_VIEWPORT viewport{};
            viewport.TopLeftX = 0.0f;
            viewport.TopLeftY = 0.0f;
            viewport.Width = static_cast<float>(sceneWidth_);
            viewport.Height = static_cast<float>(sceneHeight_);
            viewport.MinDepth = 0.0f;
            viewport.MaxDepth = 1.0f;
            commandList_->RSSetViewports(1, &viewport);

            D3D12_RECT scissor{};
            scissor.left = 0;
            scissor.top = 0;
            scissor.right = static_cast<LONG>(sceneWidth_);
            scissor.bottom = static_cast<LONG>(sceneHeight_);
            commandList_->RSSetScissorRects(1, &scissor);

            const D3D12_RESOURCE_BARRIER geometryBarriers[] =
            {
                TransitionBarrier(sceneGBufferAlbedoTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                TransitionBarrier(sceneGBufferNormalTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                TransitionBarrier(sceneGBufferMaterialTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                TransitionBarrier(sceneDepthTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE)
            };
            commandList_->ResourceBarrier(static_cast<UINT>(std::size(geometryBarriers)), geometryBarriers);

            const D3D12_CPU_DESCRIPTOR_HANDLE geometryRtvs[] =
            {
                sceneGBufferAlbedoRtv_,
                sceneGBufferNormalRtv_,
                sceneGBufferMaterialRtv_
            };
            commandList_->OMSetRenderTargets(static_cast<UINT>(std::size(geometryRtvs)), geometryRtvs, FALSE, &sceneDsvHandle_);
            commandList_->ClearRenderTargetView(sceneGBufferAlbedoRtv_, clearColor_.data(), 0, nullptr);
            commandList_->ClearRenderTargetView(sceneGBufferNormalRtv_, kClearNormal_.data(), 0, nullptr);
            commandList_->ClearRenderTargetView(sceneGBufferMaterialRtv_, kClearMaterial_.data(), 0, nullptr);
            commandList_->ClearDepthStencilView(sceneDsvHandle_, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

            ID3D12DescriptorHeap* sceneDescriptorHeaps[] = { sceneSrvHeap_.Get() };
            commandList_->SetDescriptorHeaps(1, sceneDescriptorHeaps);
            commandList_->SetGraphicsRootSignature(sceneGeometryRootSignature_.Get());
            commandList_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            commandList_->SetGraphicsRootConstantBufferView(0, sceneFrameConstantBuffer_->GetGPUVirtualAddress());
            commandList_->SetGraphicsRootDescriptorTable(2, sceneSrvHeap_->GetGPUDescriptorHandleForHeapStart());

            for (std::size_t drawIndex = 0; drawIndex < geometryDrawItems.size(); ++drawIndex)
            {
                const GeometryDrawItem& drawItem = geometryDrawItems[drawIndex];
                if (drawItem.pipelineState == nullptr || drawItem.submesh == nullptr)
                {
                    continue;
                }

                commandList_->SetPipelineState(drawItem.pipelineState);
                commandList_->SetGraphicsRootConstantBufferView(1, objectBufferBaseAddress + static_cast<UINT64>(drawIndex) * objectStride);
                commandList_->IASetVertexBuffers(0, 1, &drawItem.submesh->vertexBufferView);
                commandList_->IASetIndexBuffer(&drawItem.submesh->indexBufferView);
                commandList_->DrawIndexedInstanced(drawItem.submesh->indexCount, 1, 0, 0, 0);
            }

            const D3D12_RESOURCE_BARRIER lightingBarriers[] =
            {
                TransitionBarrier(sceneGBufferAlbedoTexture_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneGBufferNormalTexture_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneGBufferMaterialTexture_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneDepthTexture_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneColorTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET)
            };
            commandList_->ResourceBarrier(static_cast<UINT>(std::size(lightingBarriers)), lightingBarriers);

            commandList_->OMSetRenderTargets(1, &sceneColorRtv_, FALSE, nullptr);
            commandList_->SetGraphicsRootSignature(sceneLightingRootSignature_.Get());
            commandList_->SetPipelineState(sceneLightingPso_.Get());
            commandList_->SetGraphicsRootConstantBufferView(0, sceneLightingConstantBuffer_->GetGPUVirtualAddress());
            commandList_->SetGraphicsRootDescriptorTable(1, sceneGBufferAlbedoSrvGpu_);
            commandList_->SetGraphicsRootDescriptorTable(2, sceneGBufferNormalSrvGpu_);
            commandList_->SetGraphicsRootDescriptorTable(3, sceneGBufferMaterialSrvGpu_);
            commandList_->SetGraphicsRootDescriptorTable(4, sceneDepthSrvGpu_);
            commandList_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            commandList_->DrawInstanced(3, 1, 0, 0);

            const D3D12_RESOURCE_BARRIER depthRestoreBarrier = TransitionBarrier(
                sceneDepthTexture_.Get(),
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                D3D12_RESOURCE_STATE_DEPTH_WRITE);
            commandList_->ResourceBarrier(1, &depthRestoreBarrier);

            commandList_->OMSetRenderTargets(1, &sceneColorRtv_, FALSE, &sceneDsvHandle_);
            commandList_->SetGraphicsRootSignature(sceneLineRootSignature_.Get());
            commandList_->SetGraphicsRootConstantBufferView(0, sceneFrameConstantBuffer_->GetGPUVirtualAddress());
            if (lineVertexCount > 0)
            {
                commandList_->SetPipelineState(sceneLinePso_.Get());
                commandList_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
                commandList_->IASetVertexBuffers(0, 1, &sceneLineVbv_);
                commandList_->DrawInstanced(lineVertexCount, 1, 0, 0);
            }

            if (overlayLineVertexCount > 0)
            {
                commandList_->SetPipelineState(sceneOverlayLinePso_.Get());
                commandList_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
                commandList_->IASetVertexBuffers(0, 1, &sceneOverlayLineVbv_);
                commandList_->DrawInstanced(overlayLineVertexCount, 1, 0, 0);
            }

            const D3D12_RESOURCE_BARRIER sceneToShaderResource = TransitionBarrier(
                sceneColorTexture_.Get(),
                D3D12_RESOURCE_STATE_RENDER_TARGET,
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            const D3D12_RESOURCE_BARRIER depthToShaderResource = TransitionBarrier(
                sceneDepthTexture_.Get(),
                D3D12_RESOURCE_STATE_DEPTH_WRITE,
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            const D3D12_RESOURCE_BARRIER finalBarriers[] = { sceneToShaderResource, depthToShaderResource };
            commandList_->ResourceBarrier(static_cast<UINT>(std::size(finalBarriers)), finalBarriers);
            constexpr std::uint64_t kTextureBudgetEnforcementIntervalMs = 250u;
            if (textureStreamingTickMs_ >= nextTextureBudgetEnforcementTickMs_)
            {
                EnforceTextureStreamingBudget();
                nextTextureBudgetEnforcementTickMs_ = textureStreamingTickMs_ + kTextureBudgetEnforcementIntervalMs;
            }
        }

        void InvalidateTexture(const std::filesystem::path& texturePath)
        {
            if (texturePath.empty())
            {
                return;
            }

            const std::filesystem::path normalizedPath = texturePath.lexically_normal();
            const std::string normalizedKey = NormalizeAssetKey(normalizedPath);
            bool invalidated = false;
            for (auto& [key, entry] : textureCache_)
            {
                if (key != normalizedKey + "|srgb" && key != normalizedKey + "|linear")
                {
                    continue;
                }

                ReleaseTextureCacheEntryAllocation(entry);
                entry.hasTimestamp = false;
                entry.dirty = true;
                entry.error.clear();
                invalidated = true;
            }

            shaderTextureOverrideCache_.clear();
            textureAssetValidationDirty_ = true;
            if (invalidated)
            {
                RegisterSceneDependencyChange();
            }
        }

        void InvalidateMesh(const std::filesystem::path& meshPath)
        {
            if (meshPath.empty())
            {
                return;
            }

            meshCache_.erase(NormalizeAssetKey(meshPath.lexically_normal()));
            RegisterSceneDependencyChange();
        }

    private:
        void ConfigureTextureStreamingBudget(IDXGIAdapter1* adapter)
        {
            std::uint64_t memoryBudget = 0;

            ComPtr<IDXGIAdapter3> adapter3;
            if (adapter != nullptr && SUCCEEDED(adapter->QueryInterface(IID_PPV_ARGS(&adapter3))))
            {
                DXGI_QUERY_VIDEO_MEMORY_INFO localMemoryInfo{};
                if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &localMemoryInfo)))
                {
                    memoryBudget = static_cast<std::uint64_t>(static_cast<double>(localMemoryInfo.Budget) * 0.28);
                }

                if (memoryBudget == 0)
                {
                    DXGI_QUERY_VIDEO_MEMORY_INFO nonLocalMemoryInfo{};
                    if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &nonLocalMemoryInfo)))
                    {
                        memoryBudget = static_cast<std::uint64_t>(static_cast<double>(nonLocalMemoryInfo.Budget) * 0.14);
                    }
                }
            }

            if (memoryBudget == 0 && adapter != nullptr)
            {
                DXGI_ADAPTER_DESC1 desc{};
                if (SUCCEEDED(adapter->GetDesc1(&desc)))
                {
                    if (desc.DedicatedVideoMemory > 0)
                    {
                        memoryBudget = static_cast<std::uint64_t>(static_cast<double>(desc.DedicatedVideoMemory) * 0.25);
                    }
                    else if (desc.SharedSystemMemory > 0)
                    {
                        memoryBudget = static_cast<std::uint64_t>(static_cast<double>(desc.SharedSystemMemory) * 0.10);
                    }
                }
            }

            textureStreamingBudgetBytes_ = std::clamp<std::uint64_t>(
                memoryBudget,
                96ull * 1024ull * 1024ull,
                4096ull * 1024ull * 1024ull);
        }

        void CreateDevice()
        {
            ComPtr<IDXGIAdapter1> hardwareAdapter;
            for (UINT adapterIndex = 0;
                factory_->EnumAdapterByGpuPreference(
                    adapterIndex,
                    DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                    IID_PPV_ARGS(&hardwareAdapter)) != DXGI_ERROR_NOT_FOUND;
                ++adapterIndex)
            {
                DXGI_ADAPTER_DESC1 desc{};
                hardwareAdapter->GetDesc1(&desc);
                if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
                {
                    continue;
                }

                ComPtr<ID3D12Device> testDevice;
                if (SUCCEEDED(D3D12CreateDevice(hardwareAdapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&testDevice))))
                {
                    ThrowIfFailed(D3D12CreateDevice(
                        hardwareAdapter.Get(),
                        D3D_FEATURE_LEVEL_11_0,
                        IID_PPV_ARGS(&device_)),
                        "Failed to create D3D12 device.");
                    ConfigureTextureStreamingBudget(hardwareAdapter.Get());
                    return;
                }
            }

            ComPtr<IDXGIAdapter> warpAdapter;
            ThrowIfFailed(factory_->EnumWarpAdapter(IID_PPV_ARGS(&warpAdapter)), "Failed to get WARP adapter.");
            ThrowIfFailed(D3D12CreateDevice(
                warpAdapter.Get(),
                D3D_FEATURE_LEVEL_11_0,
                IID_PPV_ARGS(&device_)),
                "Failed to create WARP D3D12 device.");
            ComPtr<IDXGIAdapter1> warpAdapter1;
            if (SUCCEEDED(warpAdapter.As(&warpAdapter1)))
            {
                ConfigureTextureStreamingBudget(warpAdapter1.Get());
            }
        }

        void CreateCommandObjects()
        {
            D3D12_COMMAND_QUEUE_DESC queueDesc{};
            queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
            ThrowIfFailed(device_->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&commandQueue_)),
                "Failed to create command queue.");

            for (auto& allocator : commandAllocators_)
            {
                ThrowIfFailed(device_->CreateCommandAllocator(
                    D3D12_COMMAND_LIST_TYPE_DIRECT,
                    IID_PPV_ARGS(&allocator)),
                    "Failed to create command allocator.");
            }

            ThrowIfFailed(device_->CreateCommandList(
                0,
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                commandAllocators_[0].Get(),
                nullptr,
                IID_PPV_ARGS(&commandList_)),
                "Failed to create command list.");
            ThrowIfFailed(commandList_->Close(), "Failed to close initial command list.");

            D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc{};
            rtvHeapDesc.NumDescriptors = kRtvDescriptorCount;
            rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            ThrowIfFailed(device_->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&rtvHeap_)),
                "Failed to create RTV descriptor heap.");
            rtvDescriptorSize_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

            D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc{};
            srvHeapDesc.NumDescriptors = kImGuiDescriptorCount;
            srvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            srvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            ThrowIfFailed(device_->CreateDescriptorHeap(&srvHeapDesc, IID_PPV_ARGS(&srvHeap_)),
                "Failed to create ImGui SRV descriptor heap.");
            descriptorAllocator_.Initialize(srvHeap_.Get(), device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV), kImGuiDescriptorCount);

            D3D12_DESCRIPTOR_HEAP_DESC sceneSrvHeapDesc{};
            sceneSrvHeapDesc.NumDescriptors = kSceneSrvDescriptorCount;
            sceneSrvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            sceneSrvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            ThrowIfFailed(device_->CreateDescriptorHeap(&sceneSrvHeapDesc, IID_PPV_ARGS(&sceneSrvHeap_)),
                "Failed to create scene SRV descriptor heap.");
            sceneSrvDescriptorSize_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            sceneDescriptorAllocator_.Initialize(sceneSrvHeap_.Get(), sceneSrvDescriptorSize_, kSceneSrvDescriptorCount);

            D3D12_DESCRIPTOR_HEAP_DESC sceneRtvHeapDesc{};
            sceneRtvHeapDesc.NumDescriptors = kSceneRtvDescriptorCount;
            sceneRtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            ThrowIfFailed(device_->CreateDescriptorHeap(&sceneRtvHeapDesc, IID_PPV_ARGS(&sceneRtvHeap_)),
                "Failed to create scene RTV descriptor heap.");
            sceneRtvDescriptorSize_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

            ThrowIfFailed(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)),
                "Failed to create fence.");
            fenceEvent_ = CreateEvent(nullptr, FALSE, FALSE, nullptr);
            if (fenceEvent_ == nullptr)
            {
                throw std::runtime_error("Failed to create fence event.");
            }
        }

        void CreateSwapChain()
        {
            BOOL allowTearing = FALSE;
            if (SUCCEEDED(factory_->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing, sizeof(allowTearing))))
            {
                allowTearing_ = allowTearing != FALSE;
            }

            DXGI_SWAP_CHAIN_DESC1 swapChainDesc{};
            swapChainDesc.BufferCount = kFrameCount;
            swapChainDesc.Width = width_;
            swapChainDesc.Height = height_;
            swapChainDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            swapChainDesc.SampleDesc.Count = 1;
            if (allowTearing_)
            {
                swapChainDesc.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
            }

            ComPtr<IDXGISwapChain1> swapChain1;
            ThrowIfFailed(
                factory_->CreateSwapChainForHwnd(
                    commandQueue_.Get(),
                    hwnd_,
                    &swapChainDesc,
                    nullptr,
                    nullptr,
                    &swapChain1),
                "Failed to create swap chain.");

            ThrowIfFailed(factory_->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER), "Failed to configure DXGI window association.");
            ThrowIfFailed(swapChain1.As(&swapChain_), "Failed to acquire IDXGISwapChain3 interface.");
            frameIndex_ = swapChain_->GetCurrentBackBufferIndex();
        }

        void CreateRenderTargets()
        {
            D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = rtvHeap_->GetCPUDescriptorHandleForHeapStart();

            for (UINT i = 0; i < kFrameCount; ++i)
            {
                ThrowIfFailed(swapChain_->GetBuffer(i, IID_PPV_ARGS(&renderTargets_[i])),
                    "Failed to acquire swap chain back buffer.");
                device_->CreateRenderTargetView(renderTargets_[i].Get(), nullptr, rtvHandle);
                rtvHandle.ptr += rtvDescriptorSize_;
            }
        }

        void CreateImGui()
        {
            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            imguiContextCreated_ = true;
            ImGuizmo::SetImGuiContext(ImGui::GetCurrentContext());

            ImGuiIO& io = ImGui::GetIO();
            io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            io.FontGlobalScale = 1.0f;

            ImFontConfig fontConfig{};
            fontConfig.OversampleH = 3;
            fontConfig.OversampleV = 3;
            fontConfig.PixelSnapH = true;

            ImFont* editorFont = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 20.0f, &fontConfig);
            if (editorFont == nullptr)
            {
                editorFont = io.Fonts->AddFontDefault();
            }
            io.FontDefault = editorFont;

            ImGui::StyleColorsDark();
            ApplyImGuiTheme();

            if (!ImGui_ImplWin32_Init(hwnd_))
            {
                throw std::runtime_error("Failed to initialize ImGui Win32 backend.");
            }
            imguiWin32Initialized_ = true;

            ImGui_ImplDX12_InitInfo initInfo{};
            initInfo.Device = device_.Get();
            initInfo.CommandQueue = commandQueue_.Get();
            initInfo.NumFramesInFlight = static_cast<int>(kFrameCount);
            initInfo.RTVFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
            initInfo.DSVFormat = DXGI_FORMAT_UNKNOWN;
            initInfo.UserData = &descriptorAllocator_;
            initInfo.SrvDescriptorHeap = srvHeap_.Get();
            initInfo.SrvDescriptorAllocFn = &Dx12Renderer::AllocateImGuiDescriptor;
            initInfo.SrvDescriptorFreeFn = &Dx12Renderer::FreeImGuiDescriptor;

            if (!ImGui_ImplDX12_Init(&initInfo))
            {
                throw std::runtime_error("Failed to initialize ImGui DX12 backend.");
            }
            imguiDx12Initialized_ = true;
        }

        void CreateScenePipelines()
        {
            static constexpr const char* kLineVertexShaderSource = R"(
cbuffer SceneFrameConstants : register(b0)
{
    float4x4 viewProj;
    float4 cameraPosition;
};

struct VSInput
{
    float4 position : POSITION;
    float4 normal : NORMAL;
    float4 color : COLOR0;
};

struct VSOutput
{
    float4 position : SV_Position;
    float4 color : COLOR0;
};

VSOutput main(VSInput input)
{
    VSOutput output;
    output.position = mul(viewProj, float4(input.position.xyz, 1.0));
    output.color = input.color;
    return output;
}
)";

            static constexpr const char* kLinePixelShaderSource = R"(
struct PSInput
{
    float4 position : SV_Position;
    float4 color : COLOR0;
};

float4 main(PSInput input) : SV_Target
{
    return input.color;
}
)";

            static constexpr const char* kGeometryVertexShaderSource = R"(
cbuffer SceneFrameConstants : register(b0)
{
    float4x4 viewProj;
    float4 cameraPosition;
};

cbuffer ObjectConstants : register(b1)
{
    float4x4 model;
    float4x4 normalMatrix;
};

struct VSInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv : TEXCOORD0;
};

struct VSOutput
{
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float4 worldTangent : TEXCOORD2;
    float2 uv : TEXCOORD3;
};

VSOutput main(VSInput input)
{
    VSOutput output;
    float4 worldPosition = mul(model, float4(input.position, 1.0));
    output.position = mul(viewProj, worldPosition);
    output.worldPosition = worldPosition.xyz;
    output.worldNormal = normalize(mul((float3x3)normalMatrix, input.normal));
    output.worldTangent = float4(normalize(mul((float3x3)normalMatrix, input.tangent.xyz)), input.tangent.w);
    output.uv = input.uv;
    return output;
}
)";

            static constexpr const char* kLightingVertexShaderSource = R"(
struct VSOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

VSOutput main(uint vertexId : SV_VertexID)
{
    float2 positions[3] =
    {
        float2(-1.0, -1.0),
        float2(-1.0, 3.0),
        float2(3.0, -1.0)
    };

    float2 uvs[3] =
    {
        float2(0.0, 1.0),
        float2(0.0, -1.0),
        float2(2.0, 1.0)
    };

    VSOutput output;
    output.position = float4(positions[vertexId], 0.0, 1.0);
    output.uv = uvs[vertexId];
    return output;
}
)";

            static constexpr const char* kLightingPixelShaderSource = R"(
struct DirectionalLightData
{
    float4 direction;
    float4 colorIntensity;
    float4 tuning;
    float4 sun;
};

struct PointLightData
{
    float4 positionRange;
    float4 colorIntensity;
    float4 tuning;
};

cbuffer LightingConstants : register(b0)
{
    float4x4 inverseViewProj;
    float4 cameraPosition;
    float4 skyZenith;
    float4 skyHorizon;
    float4 skyGround;
    float4 skyLight;
    float4 skyLightGround;
    float4 atmosphereParams;
    DirectionalLightData directionalLights[4];
    PointLightData pointLights[64];
    float4 lightCounts;
};

Texture2D gbufferAlbedo : register(t0);
Texture2D gbufferNormal : register(t1);
Texture2D gbufferMaterial : register(t2);
Texture2D depthTexture : register(t3);
SamplerState sceneSampler : register(s0);

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float3 SkyColor(float3 viewDirection)
{
    float altitude = viewDirection.y;
    float upMask = saturate(altitude);
    float downMask = saturate(-altitude);
    float horizonMask = exp2(-abs(altitude) * lerp(2.0, 12.0, saturate(atmosphereParams.y)));
    float zenithBlend = pow(upMask, max(atmosphereParams.x, 0.01));
    float3 sky = lerp(skyHorizon.rgb, skyZenith.rgb, zenithBlend);
    sky = lerp(sky, skyHorizon.rgb, saturate(horizonMask * 0.65));
    sky = lerp(sky, skyGround.rgb, downMask * downMask);

    if (lightCounts.x > 0.0 && directionalLights[0].sun.x > 0.0)
    {
        float3 sunDirection = normalize(directionalLights[0].direction.xyz);
        float sunDot = saturate(dot(viewDirection, sunDirection));
        float sunSize = clamp(directionalLights[0].sun.y, 0.001, 0.18);
        float sunIntensity = directionalLights[0].sun.x;
        float sunDisc = smoothstep(1.0 - sunSize, 1.0, sunDot);
        float sunGlow = pow(sunDot, lerp(96.0, 8.0, saturate(sunSize)));
        float sunHalo = pow(sunDot, lerp(44.0, 5.0, saturate(sunSize * 5.0))) * saturate(1.0 - downMask);
        float skyLuminance = dot(sky, float3(0.2126, 0.7152, 0.0722));
        float3 warmNearSunSky = skyLuminance * float3(1.28, 1.08, 0.72);
        sky = lerp(sky, warmNearSunSky, saturate(sunHalo * 0.72));

        // Keep the direct sun and its immediate ring solar-white/warm. The surrounding sky can be blue, but the direct beam should not be.
        float sunMask = saturate(sunDisc + sunGlow * 0.32) * saturate(1.0 - downMask);
        float3 sunTint = float3(1.0, 0.965, 0.86) * (sunIntensity * 4.0);
        sky += float3(1.0, 0.78, 0.42) * (sunGlow * sunIntensity * 0.35);
        sky = lerp(sky, sunTint, sunMask);
    }

    return sky;
}

float DistributionGGX(float3 n, float3 h, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float ndoth = saturate(dot(n, h));
    float ndoth2 = ndoth * ndoth;
    float denom = ndoth2 * (a2 - 1.0) + 1.0;
    return a2 / max(3.14159265 * denom * denom, 0.0001);
}

float GeometrySchlickGGX(float ndotv, float roughness)
{
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return ndotv / max(ndotv * (1.0 - k) + k, 0.0001);
}

float GeometrySmith(float3 n, float3 v, float3 l, float roughness)
{
    return GeometrySchlickGGX(saturate(dot(n, v)), roughness) * GeometrySchlickGGX(saturate(dot(n, l)), roughness);
}

float3 FresnelSchlick(float cosTheta, float3 f0)
{
    return f0 + (1.0 - f0) * pow(1.0 - cosTheta, 5.0);
}

float3 EvaluatePbrLight(float3 albedo, float3 n, float3 v, float roughness, float metallic, float specular, float3 lightDirection, float3 lightColor, float intensity, float diffuseStrength, float specularStrength, float roughnessBoost)
{
    float3 l = normalize(lightDirection);
    float3 h = normalize(v + l);
    float ndotl = saturate(dot(n, l));
    if (ndotl <= 0.0)
    {
        return float3(0.0, 0.0, 0.0);
    }

    float tunedRoughness = saturate(roughness + roughnessBoost);
    float3 f0 = lerp(0.04.xxx * max(specular, 0.01), albedo, metallic);
    float3 f = FresnelSchlick(saturate(dot(h, v)), f0);
    float ndf = DistributionGGX(n, h, tunedRoughness);
    float g = GeometrySmith(n, v, l, tunedRoughness);
    float3 numerator = ndf * g * f;
    float denominator = max(4.0 * saturate(dot(n, v)) * ndotl, 0.0001);
    float3 specularTerm = (numerator / denominator) * specularStrength;
    float3 kd = (1.0 - f) * (1.0 - metallic);
    float3 diffuse = kd * albedo * diffuseStrength / 3.14159265;
    return (diffuse + specularTerm) * lightColor * intensity * ndotl;
}

float3 ReconstructWorldPosition(float2 uv, float depth)
{
    float2 ndc = float2(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0);
    float4 clip = float4(ndc, depth, 1.0);
    float4 world = mul(inverseViewProj, clip);
    return world.xyz / max(world.w, 0.0001);
}

float4 main(PSInput input) : SV_Target
{
    float depth = depthTexture.Sample(sceneSampler, input.uv).r;
    if (depth >= 0.99999)
    {
        if (lightCounts.z <= 0.0)
        {
            return float4(0.0, 0.0, 0.0, 1.0);
        }
        float3 skyWorld = ReconstructWorldPosition(input.uv, 1.0);
        float3 skyDirection = normalize(skyWorld - cameraPosition.xyz);
        return float4(SkyColor(skyDirection) * skyZenith.w, 1.0);
    }

    float4 albedoData = gbufferAlbedo.Sample(sceneSampler, input.uv);
    float4 normalData = gbufferNormal.Sample(sceneSampler, input.uv);
    float4 materialData = gbufferMaterial.Sample(sceneSampler, input.uv);

    float3 albedo = albedoData.rgb;
    float3 n = normalize(normalData.xyz * 2.0 - 1.0);
    float roughness = saturate(normalData.w);
    float metallic = saturate(materialData.x);
    float specular = saturate(materialData.y);

    float3 worldPos = ReconstructWorldPosition(input.uv, depth);
    float3 v = normalize(cameraPosition.xyz - worldPos);

    float3 lighting = float3(0.0, 0.0, 0.0);
    [loop]
    for (int i = 0; i < (int)lightCounts.x; ++i)
    {
        lighting += EvaluatePbrLight(
            albedo,
            n,
            v,
            roughness,
            metallic,
            specular,
            directionalLights[i].direction.xyz,
            directionalLights[i].colorIntensity.rgb,
            directionalLights[i].colorIntensity.w,
            directionalLights[i].tuning.z,
            directionalLights[i].tuning.w,
            saturate(directionalLights[i].tuning.x * 0.02));
    }

    [loop]
    for (int i = 0; i < (int)lightCounts.y; ++i)
    {
        float3 lightOffset = pointLights[i].positionRange.xyz - worldPos;
        float distance = length(lightOffset);
        float range = max(pointLights[i].positionRange.w, 0.001);
        float sourceRadius = max(pointLights[i].tuning.x, 0.01);
        float falloff = max(pointLights[i].tuning.y, 0.01);
        float rangeFade = saturate(1.0 - pow(saturate(distance / range), falloff));
        rangeFade *= rangeFade;
        float attenuation = rangeFade / max(distance * distance + sourceRadius * sourceRadius, 1.0);
        float3 pointDirection = distance > 0.001 ? lightOffset / distance : n;
        lighting += EvaluatePbrLight(
            albedo,
            n,
            v,
            roughness,
            metallic,
            specular,
            pointDirection,
            pointLights[i].colorIntensity.rgb,
            pointLights[i].colorIntensity.w * attenuation,
            pointLights[i].tuning.z,
            pointLights[i].tuning.w,
            saturate(sourceRadius / max(distance, sourceRadius)) * 0.08);
    }

    float hemisphere = saturate(n.y * 0.5 + 0.5);
    float3 skyAmbient = lerp(skyLightGround.rgb, skyLight.rgb, hemisphere);
    float3 ambient = skyAmbient * skyLight.w * skyLightGround.w * albedo * lerp(0.35, 0.08, metallic);
    float3 color = ambient + lighting;
    color = color / (1.0 + color);
    return float4(color, 1.0);
}
)";

            auto compileShader = [&](std::string_view source, const char* sourceName, const char* entryPoint, const char* target) -> CompiledShader
                {
                    std::string errorMessage;
                    CompiledShader shader = CompileShaderDxil(source, sourceName, entryPoint, target, &errorMessage);
                    if (shader.bytecode == nullptr)
                    {
                        throw std::runtime_error(errorMessage.empty() ? "Failed to compile scene shader." : errorMessage);
                    }
                    return shader;
                };

            const CompiledShader geometryVertexShader = compileShader(kGeometryVertexShaderSource, "EmbeddedGeometryVS", "main", "vs_6_6");
            const CompiledShader defaultGeometryPixelShader = compileShader(BuildMaterialPixelShaderSource(DefaultPbrShaderTemplate()), "EmbeddedDefaultMaterialPS", "main", "ps_6_6");
            const CompiledShader lineVertexShader = compileShader(kLineVertexShaderSource, "EmbeddedLineVS", "main", "vs_6_6");
            const CompiledShader linePixelShader = compileShader(kLinePixelShaderSource, "EmbeddedLinePS", "main", "ps_6_6");
            const CompiledShader lightingVertexShader = compileShader(kLightingVertexShaderSource, "EmbeddedLightingVS", "main", "vs_6_6");
            const CompiledShader lightingPixelShader = compileShader(kLightingPixelShaderSource, "EmbeddedLightingPS", "main", "ps_6_6");

            D3D12_DESCRIPTOR_RANGE geometryTextureRange{};
            geometryTextureRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            geometryTextureRange.NumDescriptors = kBindlessTextureDescriptorCount;
            geometryTextureRange.BaseShaderRegister = 0;
            geometryTextureRange.OffsetInDescriptorsFromTableStart = 0;

            D3D12_ROOT_PARAMETER geometryRootParameters[3]{};
            geometryRootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            geometryRootParameters[0].Descriptor.ShaderRegister = 0;
            geometryRootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            geometryRootParameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            geometryRootParameters[1].Descriptor.ShaderRegister = 1;
            geometryRootParameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            geometryRootParameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            geometryRootParameters[2].DescriptorTable.NumDescriptorRanges = 1;
            geometryRootParameters[2].DescriptorTable.pDescriptorRanges = &geometryTextureRange;
            geometryRootParameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

            D3D12_STATIC_SAMPLER_DESC geometrySampler{};
            geometrySampler.Filter = D3D12_FILTER_ANISOTROPIC;
            geometrySampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            geometrySampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            geometrySampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            geometrySampler.ShaderRegister = 0;
            geometrySampler.RegisterSpace = 0;
            geometrySampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            geometrySampler.MipLODBias = 0.0f;
            geometrySampler.MaxAnisotropy = 8;
            geometrySampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            geometrySampler.MinLOD = 0.0f;
            geometrySampler.MaxLOD = D3D12_FLOAT32_MAX;

            D3D12_ROOT_SIGNATURE_DESC geometryRootSignatureDesc{};
            geometryRootSignatureDesc.NumParameters = static_cast<UINT>(std::size(geometryRootParameters));
            geometryRootSignatureDesc.pParameters = geometryRootParameters;
            geometryRootSignatureDesc.NumStaticSamplers = 1;
            geometryRootSignatureDesc.pStaticSamplers = &geometrySampler;
            geometryRootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

            ComPtr<ID3DBlob> geometryRootSignatureBlob;
            ComPtr<ID3DBlob> geometryRootSignatureError;
            ThrowIfFailed(
                D3D12SerializeRootSignature(&geometryRootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &geometryRootSignatureBlob, &geometryRootSignatureError),
                "Failed to serialize geometry root signature.");
            ThrowIfFailed(
                device_->CreateRootSignature(0, geometryRootSignatureBlob->GetBufferPointer(), geometryRootSignatureBlob->GetBufferSize(), IID_PPV_ARGS(&sceneGeometryRootSignature_)),
                "Failed to create geometry root signature.");

            D3D12_DESCRIPTOR_RANGE lightingRanges[4]{};
            for (UINT index = 0; index < 4; ++index)
            {
                lightingRanges[index].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
                lightingRanges[index].NumDescriptors = 1;
                lightingRanges[index].BaseShaderRegister = index;
                lightingRanges[index].OffsetInDescriptorsFromTableStart = 0;
            }

            D3D12_ROOT_PARAMETER lightingRootParameters[5]{};
            lightingRootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            lightingRootParameters[0].Descriptor.ShaderRegister = 0;
            lightingRootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            for (UINT index = 0; index < 4; ++index)
            {
                lightingRootParameters[index + 1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                lightingRootParameters[index + 1].DescriptorTable.NumDescriptorRanges = 1;
                lightingRootParameters[index + 1].DescriptorTable.pDescriptorRanges = &lightingRanges[index];
                lightingRootParameters[index + 1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            }

            D3D12_STATIC_SAMPLER_DESC lightingSampler{};
            lightingSampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
            lightingSampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            lightingSampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            lightingSampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            lightingSampler.ShaderRegister = 0;
            lightingSampler.RegisterSpace = 0;
            lightingSampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            lightingSampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            lightingSampler.MinLOD = 0.0f;
            lightingSampler.MaxLOD = D3D12_FLOAT32_MAX;

            D3D12_ROOT_SIGNATURE_DESC lightingRootSignatureDesc{};
            lightingRootSignatureDesc.NumParameters = static_cast<UINT>(std::size(lightingRootParameters));
            lightingRootSignatureDesc.pParameters = lightingRootParameters;
            lightingRootSignatureDesc.NumStaticSamplers = 1;
            lightingRootSignatureDesc.pStaticSamplers = &lightingSampler;
            lightingRootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

            ComPtr<ID3DBlob> lightingRootSignatureBlob;
            ComPtr<ID3DBlob> lightingRootSignatureError;
            ThrowIfFailed(
                D3D12SerializeRootSignature(&lightingRootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &lightingRootSignatureBlob, &lightingRootSignatureError),
                "Failed to serialize lighting root signature.");
            ThrowIfFailed(
                device_->CreateRootSignature(0, lightingRootSignatureBlob->GetBufferPointer(), lightingRootSignatureBlob->GetBufferSize(), IID_PPV_ARGS(&sceneLightingRootSignature_)),
                "Failed to create lighting root signature.");

            D3D12_ROOT_PARAMETER lineRootParameter{};
            lineRootParameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            lineRootParameter.Descriptor.ShaderRegister = 0;
            lineRootParameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

            D3D12_ROOT_SIGNATURE_DESC lineRootSignatureDesc{};
            lineRootSignatureDesc.NumParameters = 1;
            lineRootSignatureDesc.pParameters = &lineRootParameter;
            lineRootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

            ValidateShaderRootSignature(geometryVertexShader, D3D12_SHADER_VISIBILITY_VERTEX, geometryRootSignatureDesc, "geometry vertex root signature");
            ValidateShaderRootSignature(defaultGeometryPixelShader, D3D12_SHADER_VISIBILITY_PIXEL, geometryRootSignatureDesc, "geometry pixel root signature");
            ValidateShaderRootSignature(lineVertexShader, D3D12_SHADER_VISIBILITY_VERTEX, lineRootSignatureDesc, "line vertex root signature");
            ValidateShaderRootSignature(linePixelShader, D3D12_SHADER_VISIBILITY_PIXEL, lineRootSignatureDesc, "line pixel root signature");
            ValidateShaderRootSignature(lightingVertexShader, D3D12_SHADER_VISIBILITY_VERTEX, lightingRootSignatureDesc, "lighting vertex root signature");
            ValidateShaderRootSignature(lightingPixelShader, D3D12_SHADER_VISIBILITY_PIXEL, lightingRootSignatureDesc, "lighting pixel root signature");

            ComPtr<ID3DBlob> lineRootSignatureBlob;
            ComPtr<ID3DBlob> lineRootSignatureError;
            ThrowIfFailed(
                D3D12SerializeRootSignature(&lineRootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &lineRootSignatureBlob, &lineRootSignatureError),
                "Failed to serialize line root signature.");
            ThrowIfFailed(
                device_->CreateRootSignature(0, lineRootSignatureBlob->GetBufferPointer(), lineRootSignatureBlob->GetBufferSize(), IID_PPV_ARGS(&sceneLineRootSignature_)),
                "Failed to create line root signature.");

            const D3D12_INPUT_ELEMENT_DESC lineInputLayout[] =
            {
                { "POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                { "NORMAL", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, sizeof(float) * 4, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, sizeof(float) * 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            };

            sceneGeometryVertexShader_ = geometryVertexShader.bytecode;
            defaultGeometryPso_ = CreateGeometryPipelineState(defaultGeometryPixelShader);

            {
                D3D12_GRAPHICS_PIPELINE_STATE_DESC lightingPsoDesc{};
                lightingPsoDesc.pRootSignature = sceneLightingRootSignature_.Get();
                lightingPsoDesc.VS = { lightingVertexShader.bytecode->GetBufferPointer(), lightingVertexShader.bytecode->GetBufferSize() };
                lightingPsoDesc.PS = { lightingPixelShader.bytecode->GetBufferPointer(), lightingPixelShader.bytecode->GetBufferSize() };
                lightingPsoDesc.BlendState = {};
                lightingPsoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
                lightingPsoDesc.SampleMask = UINT_MAX;
                lightingPsoDesc.RasterizerState = {};
                lightingPsoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
                lightingPsoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
                lightingPsoDesc.RasterizerState.DepthClipEnable = TRUE;
                lightingPsoDesc.DepthStencilState = {};
                lightingPsoDesc.DepthStencilState.DepthEnable = FALSE;
                lightingPsoDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
                lightingPsoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
                lightingPsoDesc.NumRenderTargets = 1;
                lightingPsoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
                lightingPsoDesc.SampleDesc.Count = 1;
                ThrowIfFailed(device_->CreateGraphicsPipelineState(&lightingPsoDesc, IID_PPV_ARGS(&sceneLightingPso_)),
                    "Failed to create lighting pipeline state.");
            }

            auto createLinePso = [&](bool enableDepth, ComPtr<ID3D12PipelineState>& outPso)
                {
                    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
                    psoDesc.pRootSignature = sceneLineRootSignature_.Get();
                    psoDesc.VS = { lineVertexShader.bytecode->GetBufferPointer(), lineVertexShader.bytecode->GetBufferSize() };
                    psoDesc.PS = { linePixelShader.bytecode->GetBufferPointer(), linePixelShader.bytecode->GetBufferSize() };
                    psoDesc.BlendState = {};
                    psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
                    psoDesc.SampleMask = UINT_MAX;
                    psoDesc.RasterizerState = {};
                    psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
                    psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
                    psoDesc.RasterizerState.DepthClipEnable = TRUE;
                    psoDesc.DepthStencilState = {};
                    psoDesc.DepthStencilState.DepthEnable = enableDepth ? TRUE : FALSE;
                    psoDesc.DepthStencilState.DepthWriteMask = enableDepth ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
                    psoDesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
                    psoDesc.InputLayout = { lineInputLayout, static_cast<UINT>(std::size(lineInputLayout)) };
                    psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
                    psoDesc.NumRenderTargets = 1;
                    psoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
                    psoDesc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
                    psoDesc.SampleDesc.Count = 1;
                    ThrowIfFailed(device_->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&outPso)),
                        "Failed to create line pipeline state.");
                };

            createLinePso(true, sceneLinePso_);
            createLinePso(false, sceneOverlayLinePso_);

            ResizeSceneVertexBuffer(sceneLineVertexBuffer_, sceneLineMapped_, sceneLineVertexCapacity_, kSceneVertexCapacity);
            ResizeSceneVertexBuffer(sceneOverlayLineVertexBuffer_, sceneOverlayLineMapped_, sceneOverlayLineVertexCapacity_, kSceneVertexCapacity);
            sceneLineScratch_.reserve(4096);
            sceneOverlayLineScratch_.reserve(1536);
        }

        void EnsureSceneResources(UINT width, UINT height)
        {
            width = std::max<UINT>(width, 1u);
            height = std::max<UINT>(height, 1u);

            if (sceneColorTexture_ != nullptr
                && sceneDepthTexture_ != nullptr
                && sceneGBufferAlbedoTexture_ != nullptr
                && sceneGBufferNormalTexture_ != nullptr
                && sceneGBufferMaterialTexture_ != nullptr
                && sceneWidth_ == width
                && sceneHeight_ == height)
            {
                return;
            }

            WaitForGpu();

            if (sceneSrvAllocated_)
            {
                descriptorAllocator_.Free(sceneSrvCpu_);
                sceneSrvAllocated_ = false;
            }

            sceneTextureId_ = 0;
            sceneColorTexture_.Reset();
            sceneDepthTexture_.Reset();
            sceneGBufferAlbedoTexture_.Reset();
            sceneGBufferNormalTexture_.Reset();
            sceneGBufferMaterialTexture_.Reset();

            if (sceneGBufferAlbedoSrvCpu_.ptr != 0)
            {
                sceneDescriptorAllocator_.Free(sceneGBufferAlbedoSrvCpu_);
                sceneGBufferAlbedoSrvCpu_ = {};
                sceneGBufferAlbedoSrvGpu_ = {};
            }
            if (sceneGBufferNormalSrvCpu_.ptr != 0)
            {
                sceneDescriptorAllocator_.Free(sceneGBufferNormalSrvCpu_);
                sceneGBufferNormalSrvCpu_ = {};
                sceneGBufferNormalSrvGpu_ = {};
            }
            if (sceneGBufferMaterialSrvCpu_.ptr != 0)
            {
                sceneDescriptorAllocator_.Free(sceneGBufferMaterialSrvCpu_);
                sceneGBufferMaterialSrvCpu_ = {};
                sceneGBufferMaterialSrvGpu_ = {};
            }
            if (sceneDepthSrvCpu_.ptr != 0)
            {
                sceneDescriptorAllocator_.Free(sceneDepthSrvCpu_);
                sceneDepthSrvCpu_ = {};
                sceneDepthSrvGpu_ = {};
            }

            if (sceneDsvHeap_ == nullptr)
            {
                D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc{};
                dsvHeapDesc.NumDescriptors = 1;
                dsvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
                ThrowIfFailed(device_->CreateDescriptorHeap(&dsvHeapDesc, IID_PPV_ARGS(&sceneDsvHeap_)), "Failed to create scene DSV heap.");
            }

            sceneWidth_ = width;
            sceneHeight_ = height;

            D3D12_HEAP_PROPERTIES heapProps{};
            heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

            D3D12_RESOURCE_DESC colorDesc{};
            colorDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            colorDesc.Width = sceneWidth_;
            colorDesc.Height = sceneHeight_;
            colorDesc.DepthOrArraySize = 1;
            colorDesc.MipLevels = 1;
            colorDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            colorDesc.SampleDesc.Count = 1;
            colorDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            colorDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

            D3D12_CLEAR_VALUE colorClear{};
            colorClear.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            colorClear.Color[0] = 0.06f;
            colorClear.Color[1] = 0.08f;
            colorClear.Color[2] = 0.10f;
            colorClear.Color[3] = 1.0f;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &colorDesc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    &colorClear,
                    IID_PPV_ARGS(&sceneColorTexture_)),
                "Failed to create scene color texture.");

            D3D12_CPU_DESCRIPTOR_HANDLE sceneRtvHandle = sceneRtvHeap_->GetCPUDescriptorHandleForHeapStart();
            sceneColorRtv_ = sceneRtvHandle;
            device_->CreateRenderTargetView(sceneColorTexture_.Get(), nullptr, sceneColorRtv_);

            sceneRtvHandle.ptr += sceneRtvDescriptorSize_;
            sceneGBufferAlbedoRtv_ = sceneRtvHandle;
            sceneRtvHandle.ptr += sceneRtvDescriptorSize_;
            sceneGBufferNormalRtv_ = sceneRtvHandle;
            sceneRtvHandle.ptr += sceneRtvDescriptorSize_;
            sceneGBufferMaterialRtv_ = sceneRtvHandle;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &colorDesc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    &colorClear,
                    IID_PPV_ARGS(&sceneGBufferAlbedoTexture_)),
                "Failed to create scene albedo texture.");
            device_->CreateRenderTargetView(sceneGBufferAlbedoTexture_.Get(), nullptr, sceneGBufferAlbedoRtv_);

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &colorDesc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    &colorClear,
                    IID_PPV_ARGS(&sceneGBufferNormalTexture_)),
                "Failed to create scene normal texture.");
            device_->CreateRenderTargetView(sceneGBufferNormalTexture_.Get(), nullptr, sceneGBufferNormalRtv_);

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &colorDesc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    &colorClear,
                    IID_PPV_ARGS(&sceneGBufferMaterialTexture_)),
                "Failed to create scene material texture.");
            device_->CreateRenderTargetView(sceneGBufferMaterialTexture_.Get(), nullptr, sceneGBufferMaterialRtv_);

            D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
            dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
            dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;

            D3D12_RESOURCE_DESC depthDesc{};
            depthDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            depthDesc.Width = sceneWidth_;
            depthDesc.Height = sceneHeight_;
            depthDesc.DepthOrArraySize = 1;
            depthDesc.MipLevels = 1;
            depthDesc.Format = DXGI_FORMAT_R32_TYPELESS;
            depthDesc.SampleDesc.Count = 1;
            depthDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            depthDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

            D3D12_CLEAR_VALUE depthClear{};
            depthClear.Format = DXGI_FORMAT_D32_FLOAT;
            depthClear.DepthStencil.Depth = 1.0f;
            depthClear.DepthStencil.Stencil = 0;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &depthDesc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    &depthClear,
                    IID_PPV_ARGS(&sceneDepthTexture_)),
                "Failed to create scene depth texture.");

            sceneDsvHandle_ = sceneDsvHeap_->GetCPUDescriptorHandleForHeapStart();
            device_->CreateDepthStencilView(sceneDepthTexture_.Get(), &dsvDesc, sceneDsvHandle_);

            descriptorAllocator_.Allocate(&sceneSrvCpu_, &sceneSrvGpu_);
            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.Texture2D.MipLevels = 1;
            device_->CreateShaderResourceView(sceneColorTexture_.Get(), &srvDesc, sceneSrvCpu_);
            sceneTextureId_ = static_cast<ImTextureID>(sceneSrvGpu_.ptr);
            sceneSrvAllocated_ = true;

            sceneDescriptorAllocator_.Allocate(&sceneGBufferAlbedoSrvCpu_, &sceneGBufferAlbedoSrvGpu_);
            device_->CreateShaderResourceView(sceneGBufferAlbedoTexture_.Get(), &srvDesc, sceneGBufferAlbedoSrvCpu_);

            sceneDescriptorAllocator_.Allocate(&sceneGBufferNormalSrvCpu_, &sceneGBufferNormalSrvGpu_);
            device_->CreateShaderResourceView(sceneGBufferNormalTexture_.Get(), &srvDesc, sceneGBufferNormalSrvCpu_);

            sceneDescriptorAllocator_.Allocate(&sceneGBufferMaterialSrvCpu_, &sceneGBufferMaterialSrvGpu_);
            device_->CreateShaderResourceView(sceneGBufferMaterialTexture_.Get(), &srvDesc, sceneGBufferMaterialSrvCpu_);

            sceneDescriptorAllocator_.Allocate(&sceneDepthSrvCpu_, &sceneDepthSrvGpu_);
            D3D12_SHADER_RESOURCE_VIEW_DESC depthSrvDesc{};
            depthSrvDesc.Format = DXGI_FORMAT_R32_FLOAT;
            depthSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            depthSrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            depthSrvDesc.Texture2D.MipLevels = 1;
            device_->CreateShaderResourceView(sceneDepthTexture_.Get(), &depthSrvDesc, sceneDepthSrvCpu_);
            ++sceneDependencyEpoch_;
        }

        static UINT AlignConstantBufferSize(UINT size)
        {
            return (size + 255u) & ~255u;
        }

        static UINT64 AlignUploadOffset(UINT64 value, UINT64 alignment)
        {
            return (value + alignment - 1u) & ~(alignment - 1u);
        }

        UINT64 AllocateTextureArrayUploadRange(UINT64 sizeBytes, UINT64 alignment)
        {
            TextureUploadRing& ring = textureArrayUploadRings_[frameIndex_];
            const UINT64 alignedOffset = AlignUploadOffset(ring.offset, alignment);
            const UINT64 requiredCapacity = alignedOffset + sizeBytes;
            if (requiredCapacity > ring.capacity || ring.resource == nullptr || ring.mapped == nullptr)
            {
                constexpr UINT64 kInitialTextureArrayUploadBytes = 8ull * 1024ull * 1024ull;
                UINT64 newCapacity = std::max(requiredCapacity, kInitialTextureArrayUploadBytes);
                if (ring.capacity > 0)
                {
                    newCapacity = std::max(newCapacity, ring.capacity * 2u);
                }

                if (ring.resource != nullptr)
                {
                    if (ring.mapped != nullptr)
                    {
                        ring.resource->Unmap(0, nullptr);
                    }
                    frameUploadGarbage_[frameIndex_].push_back(ring.resource);
                }

                D3D12_HEAP_PROPERTIES uploadHeap{};
                uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

                D3D12_RESOURCE_DESC uploadDesc{};
                uploadDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                uploadDesc.Width = newCapacity;
                uploadDesc.Height = 1;
                uploadDesc.DepthOrArraySize = 1;
                uploadDesc.MipLevels = 1;
                uploadDesc.SampleDesc.Count = 1;
                uploadDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

                ring.resource.Reset();
                ring.mapped = nullptr;
                ring.capacity = 0;
                ring.offset = 0;

                ThrowIfFailed(
                    device_->CreateCommittedResource(
                        &uploadHeap,
                        D3D12_HEAP_FLAG_NONE,
                        &uploadDesc,
                        D3D12_RESOURCE_STATE_GENERIC_READ,
                        nullptr,
                        IID_PPV_ARGS(&ring.resource)),
                    "Failed to create texture array upload ring buffer.");
                ThrowIfFailed(ring.resource->Map(0, nullptr, reinterpret_cast<void**>(&ring.mapped)),
                    "Failed to map texture array upload ring buffer.");
                ring.capacity = newCapacity;
            }

            const UINT64 offset = AlignUploadOffset(ring.offset, alignment);
            ring.offset = offset + sizeBytes;
            return offset;
        }

        bool EnsureConstantBufferCapacity(
            ComPtr<ID3D12Resource>& resource,
            std::uint8_t*& mappedBytes,
            UINT& capacityBytes,
            UINT requiredBytes)
        {
            if (requiredBytes <= capacityBytes && resource != nullptr && mappedBytes != nullptr)
            {
                return false;
            }

            const UINT newCapacity = std::max(requiredBytes, capacityBytes == 0 ? 256u : capacityBytes * 2u);

            resource.Reset();
            mappedBytes = nullptr;

            D3D12_HEAP_PROPERTIES heapProps{};
            heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;

            D3D12_RESOURCE_DESC resourceDesc{};
            resourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            resourceDesc.Width = newCapacity;
            resourceDesc.Height = 1;
            resourceDesc.DepthOrArraySize = 1;
            resourceDesc.MipLevels = 1;
            resourceDesc.SampleDesc.Count = 1;
            resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &resourceDesc,
                    D3D12_RESOURCE_STATE_GENERIC_READ,
                    nullptr,
                    IID_PPV_ARGS(&resource)),
                "Failed to create scene constant buffer.");

            void* mapped = nullptr;
            ThrowIfFailed(resource->Map(0, nullptr, &mapped), "Failed to map scene constant buffer.");
            mappedBytes = static_cast<std::uint8_t*>(mapped);
            capacityBytes = newCapacity;
            return true;
        }

        std::string NormalizeAssetKey(const std::filesystem::path& path) const
        {
            return ToLowerAsciiCopy(path.lexically_normal().generic_string());
        }

        UINT SceneSrvDescriptorIndex(D3D12_GPU_DESCRIPTOR_HANDLE handle) const
        {
            if (sceneSrvHeap_ == nullptr || sceneSrvDescriptorSize_ == 0 || handle.ptr == 0)
            {
                return 0;
            }

            const D3D12_GPU_DESCRIPTOR_HANDLE heapStart = sceneSrvHeap_->GetGPUDescriptorHandleForHeapStart();
            if (handle.ptr < heapStart.ptr)
            {
                return 0;
            }

            const UINT64 offset = handle.ptr - heapStart.ptr;
            return static_cast<UINT>(offset / static_cast<UINT64>(sceneSrvDescriptorSize_));
        }

        std::string BuildTextureArrayBatchKey(UINT width, UINT height, UINT mipCount, DXGI_FORMAT format) const
        {
            return std::to_string(width)
                + "x"
                + std::to_string(height)
                + "|m"
                + std::to_string(mipCount)
                + "|f"
                + std::to_string(static_cast<UINT>(format));
        }

        UINT EstimateTextureArrayBatchCapacity(std::uint64_t estimatedBytesPerTexture) const
        {
            const std::uint64_t safeBytes = std::max<std::uint64_t>(estimatedBytesPerTexture, 1ull);
            const std::uint64_t targetBytes = static_cast<std::uint64_t>(kTextureArrayBatchTargetBytes);
            const std::uint64_t dynamicCapacity = std::max<std::uint64_t>(1ull, targetBytes / safeBytes);
            return static_cast<UINT>(std::clamp<std::uint64_t>(dynamicCapacity, 1ull, static_cast<std::uint64_t>(kTextureArrayBatchMaxSlices)));
        }

        bool EnsureTextureArrayBatchResource(TextureArrayBatch& batch, std::string& outError)
        {
            if (batch.resource != nullptr)
            {
                return true;
            }

            if (batch.width == 0 || batch.height == 0 || batch.mipCount == 0 || batch.capacity == 0 || batch.format == DXGI_FORMAT_UNKNOWN)
            {
                outError = "Invalid texture array batch description.";
                return false;
            }

            D3D12_HEAP_PROPERTIES defaultHeap{};
            defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

            D3D12_RESOURCE_DESC textureDesc{};
            textureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            textureDesc.Width = batch.width;
            textureDesc.Height = batch.height;
            textureDesc.DepthOrArraySize = static_cast<UINT16>(std::min<UINT>(batch.capacity, std::numeric_limits<UINT16>::max()));
            textureDesc.MipLevels = static_cast<UINT16>(std::min<UINT>(batch.mipCount, std::numeric_limits<UINT16>::max()));
            textureDesc.Format = batch.format;
            textureDesc.SampleDesc.Count = 1;
            textureDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

            const HRESULT hr = device_->CreateCommittedResource(
                &defaultHeap,
                D3D12_HEAP_FLAG_NONE,
                &textureDesc,
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                nullptr,
                IID_PPV_ARGS(&batch.resource));
            if (FAILED(hr))
            {
                outError = "Failed to create texture array batch resource.";
                return false;
            }

            return true;
        }

        bool AcquireTextureArraySlice(
            UINT width,
            UINT height,
            UINT mipCount,
            DXGI_FORMAT format,
            std::uint64_t estimatedBytesPerTexture,
            std::size_t& outBatchIndex,
            UINT& outSlice,
            std::string& outError)
        {
            if (width == 0 || height == 0 || mipCount == 0 || format == DXGI_FORMAT_UNKNOWN)
            {
                outError = "Invalid texture array slice request.";
                return false;
            }

            const std::string key = BuildTextureArrayBatchKey(width, height, mipCount, format);
            auto& candidateBatches = textureArrayBatchLookup_[key];
            for (const std::size_t batchIndex : candidateBatches)
            {
                if (batchIndex >= textureArrayBatches_.size())
                {
                    continue;
                }

                TextureArrayBatch& batch = textureArrayBatches_[batchIndex];
                if (batch.freeSlices.empty())
                {
                    continue;
                }

                if (!EnsureTextureArrayBatchResource(batch, outError))
                {
                    return false;
                }

                outSlice = batch.freeSlices.back();
                batch.freeSlices.pop_back();
                if (batch.freeSliceMask.size() == batch.capacity)
                {
                    batch.freeSliceMask[outSlice] = false;
                }
                ++batch.liveSliceCount;
                outBatchIndex = batchIndex;
                return true;
            }

            TextureArrayBatch batch{};
            batch.width = width;
            batch.height = height;
            batch.mipCount = mipCount;
            batch.format = format;
            batch.capacity = EstimateTextureArrayBatchCapacity(estimatedBytesPerTexture);
            batch.key = key;
            batch.freeSlices.reserve(batch.capacity);
            batch.freeSliceMask.assign(batch.capacity, true);
            for (UINT slice = batch.capacity; slice > 0; --slice)
            {
                batch.freeSlices.push_back(slice - 1);
            }

            if (!EnsureTextureArrayBatchResource(batch, outError))
            {
                return false;
            }

            textureArrayBatches_.push_back(std::move(batch));
            const std::size_t createdBatchIndex = textureArrayBatches_.size() - 1;
            candidateBatches.push_back(createdBatchIndex);

            TextureArrayBatch& createdBatch = textureArrayBatches_[createdBatchIndex];
            outSlice = createdBatch.freeSlices.back();
            createdBatch.freeSlices.pop_back();
            if (createdBatch.freeSliceMask.size() == createdBatch.capacity)
            {
                createdBatch.freeSliceMask[outSlice] = false;
            }
            createdBatch.liveSliceCount = 1;
            outBatchIndex = createdBatchIndex;
            return true;
        }

        void ReleaseTextureArraySlice(std::size_t batchIndex, UINT slice)
        {
            if (batchIndex == std::numeric_limits<std::size_t>::max() || batchIndex >= textureArrayBatches_.size())
            {
                return;
            }

            TextureArrayBatch& batch = textureArrayBatches_[batchIndex];
            if (batch.capacity == 0 || slice >= batch.capacity)
            {
                return;
            }

            if (batch.freeSliceMask.size() != batch.capacity)
            {
                batch.freeSliceMask.assign(batch.capacity, false);
                for (UINT freeSlice : batch.freeSlices)
                {
                    if (freeSlice < batch.capacity)
                    {
                        batch.freeSliceMask[freeSlice] = true;
                    }
                }
            }

            if (!batch.freeSliceMask[slice])
            {
                batch.freeSlices.push_back(slice);
                batch.freeSliceMask[slice] = true;
                if (batch.liveSliceCount > 0)
                {
                    --batch.liveSliceCount;
                }
            }

            if (batch.liveSliceCount == 0)
            {
                batch.resource.Reset();
            }
        }

        void ReleaseTextureCacheEntryAllocation(TextureCacheEntry& entry)
        {
            entry.resource.Reset();

            if (entry.arrayAllocated)
            {
                ReleaseTextureArraySlice(entry.arrayBatchIndex, entry.arraySlice);
                entry.arrayAllocated = false;
                entry.arrayBatchIndex = std::numeric_limits<std::size_t>::max();
                entry.arraySlice = 0;
            }

            entry.loaded = false;
            entry.estimatedBytes = 0;
            entry.width = 0;
            entry.height = 0;
            entry.mipCount = 0;
            entry.format = DXGI_FORMAT_UNKNOWN;
            entry.dirty = true;
        }

        bool CreateTextureArraySliceView(const TextureCacheEntry& entry, std::string& outError)
        {
            if (!entry.arrayAllocated || entry.arrayBatchIndex >= textureArrayBatches_.size())
            {
                outError = "Texture array slice is not allocated.";
                return false;
            }

            const TextureArrayBatch& batch = textureArrayBatches_[entry.arrayBatchIndex];
            if (batch.resource == nullptr)
            {
                outError = "Texture array batch resource is missing.";
                return false;
            }

            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format = batch.format;
            srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.Texture2DArray.MostDetailedMip = 0;
            srvDesc.Texture2DArray.MipLevels = batch.mipCount;
            srvDesc.Texture2DArray.FirstArraySlice = entry.arraySlice;
            srvDesc.Texture2DArray.ArraySize = 1;
            srvDesc.Texture2DArray.PlaneSlice = 0;
            srvDesc.Texture2DArray.ResourceMinLODClamp = 0.0f;
            device_->CreateShaderResourceView(batch.resource.Get(), &srvDesc, entry.srvCpu);
            return true;
        }

        struct UploadMipData
        {
            const std::uint8_t* data = nullptr;
            UINT rowBytes = 0;
            UINT width = 0;
            UINT height = 0;
        };

        bool UploadTextureMipsToArraySlice(
            const std::vector<UploadMipData>& mips,
            std::size_t batchIndex,
            UINT slice,
            std::string& outError)
        {
            if (batchIndex >= textureArrayBatches_.size())
            {
                outError = "Texture array batch index is out of range.";
                return false;
            }

            TextureArrayBatch& batch = textureArrayBatches_[batchIndex];
            if (batch.resource == nullptr)
            {
                outError = "Texture array batch resource is not available.";
                return false;
            }

            if (slice >= batch.capacity || mips.empty() || mips.size() != batch.mipCount)
            {
                outError = "Texture mip payload does not match the target batch.";
                return false;
            }

            D3D12_RESOURCE_DESC stagingDesc{};
            stagingDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            stagingDesc.Width = batch.width;
            stagingDesc.Height = batch.height;
            stagingDesc.DepthOrArraySize = 1;
            stagingDesc.MipLevels = static_cast<UINT16>(batch.mipCount);
            stagingDesc.Format = batch.format;
            stagingDesc.SampleDesc.Count = 1;
            stagingDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

            UINT64 uploadBytes = 0;
            std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(batch.mipCount);
            std::vector<UINT> numRows(batch.mipCount);
            std::vector<UINT64> rowBytes(batch.mipCount);
            device_->GetCopyableFootprints(&stagingDesc, 0, batch.mipCount, 0, footprints.data(), numRows.data(), rowBytes.data(), &uploadBytes);

            const UINT64 uploadOffset = AllocateTextureArrayUploadRange(uploadBytes, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
            TextureUploadRing& uploadRing = textureArrayUploadRings_[frameIndex_];
            for (UINT mipIndex = 0; mipIndex < batch.mipCount; ++mipIndex)
            {
                const UploadMipData& mip = mips[mipIndex];
                if (mip.data == nullptr || mip.rowBytes == 0)
                {
                    outError = "Texture mip payload is incomplete.";
                    return false;
                }

                const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& footprint = footprints[mipIndex];
                for (UINT row = 0; row < numRows[mipIndex]; ++row)
                {
                    const std::uint8_t* sourceRow = mip.data + static_cast<std::size_t>(row) * mip.rowBytes;
                    std::uint8_t* destinationRow = uploadRing.mapped + uploadOffset + footprint.Offset + static_cast<std::size_t>(row) * footprint.Footprint.RowPitch;
                    std::memcpy(destinationRow, sourceRow, mip.rowBytes);
                }
            }

            const D3D12_RESOURCE_BARRIER toCopyDest = TransitionBarrier(batch.resource.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
            commandList_->ResourceBarrier(1, &toCopyDest);

            for (UINT mipIndex = 0; mipIndex < batch.mipCount; ++mipIndex)
            {
                D3D12_TEXTURE_COPY_LOCATION destination{};
                destination.pResource = batch.resource.Get();
                destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                destination.SubresourceIndex = CalcSubresourceIndex(mipIndex, slice, 0, batch.mipCount, batch.capacity);

                D3D12_TEXTURE_COPY_LOCATION source{};
                source.pResource = uploadRing.resource.Get();
                source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                source.PlacedFootprint = footprints[mipIndex];
                source.PlacedFootprint.Offset += uploadOffset;
                commandList_->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
            }

            const D3D12_RESOURCE_BARRIER toShaderResource = TransitionBarrier(batch.resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            commandList_->ResourceBarrier(1, &toShaderResource);
            return true;
        }

        void BeginTextureStreamingFrame()
        {
            ++textureStreamingFrame_;
            textureStreamingTickMs_ = static_cast<std::uint64_t>(::GetTickCount64());
        }

        void EnforceTextureStreamingBudget()
        {
            constexpr std::uint64_t kEvictTextureAfterMs = 2000u;
            constexpr std::uint64_t kReleaseDescriptorAfterMs = 10000u;

            textureStreamingResidentBytes_ = 0;
            for (const auto& [key, entry] : textureCache_)
            {
                (void)key;
                if (entry.loaded)
                {
                    textureStreamingResidentBytes_ += entry.estimatedBytes;
                }
            }

            if (textureStreamingResidentBytes_ <= textureStreamingBudgetBytes_)
            {
                return;
            }

            std::vector<std::string> evictionKeys;
            evictionKeys.reserve(textureCache_.size());
            for (const auto& [key, entry] : textureCache_)
            {
                if (entry.loaded && entry.lastUsedTickMs + kEvictTextureAfterMs < textureStreamingTickMs_)
                {
                    evictionKeys.push_back(key);
                }
            }

            std::sort(evictionKeys.begin(), evictionKeys.end(),
                [this](const std::string& lhs, const std::string& rhs)
                {
                    return textureCache_.at(lhs).lastUsedFrame < textureCache_.at(rhs).lastUsedFrame;
                });

            bool evictedAny = false;
            for (const std::string& key : evictionKeys)
            {
                TextureCacheEntry& entry = textureCache_[key];
                if (!entry.loaded)
                {
                    continue;
                }

                const std::uint64_t bytes = entry.estimatedBytes;
                ReleaseTextureCacheEntryAllocation(entry);
                textureStreamingResidentBytes_ = textureStreamingResidentBytes_ > bytes ? textureStreamingResidentBytes_ - bytes : 0;
                evictedAny = true;

                if (textureStreamingResidentBytes_ <= textureStreamingBudgetBytes_)
                {
                    break;
                }
            }

            for (auto& [key, entry] : textureCache_)
            {
                (void)key;
                if (entry.loaded || !entry.descriptorAllocated)
                {
                    continue;
                }

                if (entry.lastUsedTickMs + kReleaseDescriptorAfterMs >= textureStreamingTickMs_)
                {
                    continue;
                }

                sceneDescriptorAllocator_.Free(entry.srvCpu);
                entry.srvCpu = {};
                entry.srvGpu = {};
                entry.descriptorAllocated = false;
            }

            if (evictedAny)
            {
                RegisterSceneDependencyChange();
            }
        }

        std::filesystem::path ResolveProjectAssetPath(const std::filesystem::path& contentRoot, const std::string& assetPath) const
        {
            if (assetPath.empty())
            {
                return {};
            }

            std::filesystem::path path = std::filesystem::path(assetPath);
            if (path.is_absolute())
            {
                return path.lexically_normal();
            }

            if (contentRoot.empty())
            {
                return path.lexically_normal();
            }

            return (contentRoot / path).lexically_normal();
        }

        std::filesystem::path ResolveOptimizedTexturePath(const std::filesystem::path& texturePath) const
        {
            if (IsSourceTextureAssetPath(texturePath))
            {
                const std::filesystem::path optimizedPath = OptimizedTexturePathForSource(texturePath);
                std::error_code ec;
                if (std::filesystem::exists(optimizedPath, ec) && !ec)
                {
                    return optimizedPath.lexically_normal();
                }
            }

            return texturePath.lexically_normal();
        }

        MeshCacheEntry* FindMeshCacheEntry(const std::filesystem::path& absolutePath)
        {
            if (absolutePath.empty())
            {
                return nullptr;
            }

            const auto it = meshCache_.find(NormalizeAssetKey(absolutePath));
            return it != meshCache_.end() ? &it->second : nullptr;
        }

        const MeshCacheEntry* FindMeshCacheEntry(const std::filesystem::path& absolutePath) const
        {
            if (absolutePath.empty())
            {
                return nullptr;
            }

            const auto it = meshCache_.find(NormalizeAssetKey(absolutePath));
            return it != meshCache_.end() ? &it->second : nullptr;
        }

        void RegisterSceneDependencyChange()
        {
            ++sceneDependencyEpoch_;
        }

        bool EnsureWicFactory()
        {
            if (wicFactory_ != nullptr)
            {
                return true;
            }

            const HRESULT initHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            if (SUCCEEDED(initHr))
            {
                rendererComInitialized_ = true;
            }
            else if (initHr != RPC_E_CHANGED_MODE)
            {
                return false;
            }

            return SUCCEEDED(CoCreateInstance(
                CLSID_WICImagingFactory,
                nullptr,
                CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(&wicFactory_)));
        }

        bool LoadImageRgba8(
            const std::filesystem::path& texturePath,
            std::vector<std::uint8_t>& outPixels,
            UINT& outWidth,
            UINT& outHeight,
            std::string& outError)
        {
            if (!EnsureWicFactory())
            {
                outError = "Failed to initialize WIC.";
                return false;
            }

            ComPtr<IWICBitmapDecoder> decoder;
            HRESULT hr = wicFactory_->CreateDecoderFromFilename(texturePath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
            if (FAILED(hr))
            {
                outError = "Failed to open texture: " + texturePath.generic_string();
                return false;
            }

            ComPtr<IWICBitmapFrameDecode> frame;
            hr = decoder->GetFrame(0, &frame);
            if (FAILED(hr))
            {
                outError = "Failed to decode texture frame: " + texturePath.generic_string();
                return false;
            }

            hr = frame->GetSize(&outWidth, &outHeight);
            if (FAILED(hr) || outWidth == 0 || outHeight == 0)
            {
                outError = "Invalid texture dimensions: " + texturePath.generic_string();
                return false;
            }

            ComPtr<IWICFormatConverter> converter;
            hr = wicFactory_->CreateFormatConverter(&converter);
            if (FAILED(hr))
            {
                outError = "Failed to create texture converter.";
                return false;
            }

            hr = converter->Initialize(
                frame.Get(),
                GUID_WICPixelFormat32bppRGBA,
                WICBitmapDitherTypeNone,
                nullptr,
                0.0,
                WICBitmapPaletteTypeCustom);
            if (FAILED(hr))
            {
                outError = "Failed to convert texture to RGBA8: " + texturePath.generic_string();
                return false;
            }

            outPixels.resize(static_cast<std::size_t>(outWidth) * static_cast<std::size_t>(outHeight) * 4u);
            hr = converter->CopyPixels(nullptr, outWidth * 4u, static_cast<UINT>(outPixels.size()), outPixels.data());
            if (FAILED(hr))
            {
                outError = "Failed to read texture pixels: " + texturePath.generic_string();
                return false;
            }

            return true;
        }

        bool CreateTextureFromPixels(
            const std::uint8_t* pixels,
            UINT width,
            UINT height,
            bool srgb,
            ComPtr<ID3D12Resource>& outTexture,
            D3D12_CPU_DESCRIPTOR_HANDLE srvCpu,
            std::string& outError)
        {
            if (pixels == nullptr || width == 0 || height == 0)
            {
                outError = "Invalid texture upload payload.";
                return false;
            }

            D3D12_HEAP_PROPERTIES defaultHeap{};
            defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

            D3D12_RESOURCE_DESC textureDesc{};
            textureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            textureDesc.Width = width;
            textureDesc.Height = height;
            textureDesc.DepthOrArraySize = 1;
            textureDesc.MipLevels = 1;
            textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            textureDesc.SampleDesc.Count = 1;
            textureDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &defaultHeap,
                    D3D12_HEAP_FLAG_NONE,
                    &textureDesc,
                    D3D12_RESOURCE_STATE_COPY_DEST,
                    nullptr,
                    IID_PPV_ARGS(&outTexture)),
                "Failed to create texture resource.");

            UINT64 uploadBytes = 0;
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            UINT numRows = 0;
            UINT64 rowBytes = 0;
            device_->GetCopyableFootprints(&textureDesc, 0, 1, 0, &footprint, &numRows, &rowBytes, &uploadBytes);

            D3D12_HEAP_PROPERTIES uploadHeap{};
            uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

            D3D12_RESOURCE_DESC uploadDesc{};
            uploadDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            uploadDesc.Width = uploadBytes;
            uploadDesc.Height = 1;
            uploadDesc.DepthOrArraySize = 1;
            uploadDesc.MipLevels = 1;
            uploadDesc.SampleDesc.Count = 1;
            uploadDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

            ComPtr<ID3D12Resource> uploadResource;
            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &uploadHeap,
                    D3D12_HEAP_FLAG_NONE,
                    &uploadDesc,
                    D3D12_RESOURCE_STATE_GENERIC_READ,
                    nullptr,
                    IID_PPV_ARGS(&uploadResource)),
                "Failed to create texture upload buffer.");

            std::uint8_t* mapped = nullptr;
            ThrowIfFailed(uploadResource->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "Failed to map texture upload buffer.");
            for (UINT row = 0; row < height; ++row)
            {
                const std::uint8_t* sourceRow = pixels + static_cast<std::size_t>(row) * static_cast<std::size_t>(width) * 4u;
                std::uint8_t* destinationRow = mapped + footprint.Offset + static_cast<std::size_t>(row) * footprint.Footprint.RowPitch;
                std::memcpy(destinationRow, sourceRow, static_cast<std::size_t>(width) * 4u);
            }
            uploadResource->Unmap(0, nullptr);

            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = outTexture.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            destination.SubresourceIndex = 0;

            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = uploadResource.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            source.PlacedFootprint = footprint;

            commandList_->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
            const D3D12_RESOURCE_BARRIER toShaderResource = TransitionBarrier(outTexture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            commandList_->ResourceBarrier(1, &toShaderResource);

            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
            srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.Texture2D.MostDetailedMip = 0;
            srvDesc.Texture2D.MipLevels = 1;
            srvDesc.Texture2D.PlaneSlice = 0;
            srvDesc.Texture2D.ResourceMinLODClamp = 0.0f;
            device_->CreateShaderResourceView(outTexture.Get(), &srvDesc, srvCpu);

            frameUploadGarbage_[frameIndex_].push_back(uploadResource);
            return true;
        }

        bool LoadDdsDxt1(const std::filesystem::path& texturePath, bool srgb, DdsTextureData& outTexture, std::string& outError)
        {
            std::ifstream file(texturePath, std::ios::binary);
            if (!file)
            {
                outError = "Failed to open DDS texture: " + texturePath.generic_string();
                return false;
            }

            auto readU32 = [&]() -> std::uint32_t
                {
                    std::uint32_t value = 0;
                    file.read(reinterpret_cast<char*>(&value), sizeof(value));
                    return value;
                };

            char magic[4]{};
            file.read(magic, sizeof(magic));
            if (std::strncmp(magic, "DDS ", 4) != 0)
            {
                outError = "Invalid DDS texture: " + texturePath.generic_string();
                return false;
            }

            const std::uint32_t headerSize = readU32();
            if (headerSize != 124u)
            {
                outError = "Unsupported DDS header: " + texturePath.generic_string();
                return false;
            }

            (void)readU32();
            const std::uint32_t height = readU32();
            const std::uint32_t width = readU32();
            (void)readU32();
            (void)readU32();
            const std::uint32_t mipCount = readU32();
            for (int i = 0; i < 11; ++i) { (void)readU32(); }
            const std::uint32_t pixelFormatSize = readU32();
            const std::uint32_t pixelFlags = readU32();
            const std::uint32_t fourCc = readU32();
            for (int i = 0; i < 5; ++i) { (void)readU32(); }
            for (int i = 0; i < 5; ++i) { (void)readU32(); }

            if (pixelFormatSize != 32u || (pixelFlags & 0x4u) == 0 || fourCc != 0x31545844u || width == 0 || height == 0)
            {
                outError = "Only DXT1 DDS textures are supported right now: " + texturePath.generic_string();
                return false;
            }

            const UINT safeMipCount = std::max(1u, mipCount);
            outTexture.mips.clear();
            outTexture.mips.reserve(safeMipCount);
            UINT mipWidth = width;
            UINT mipHeight = height;
            for (UINT mipIndex = 0; mipIndex < safeMipCount; ++mipIndex)
            {
                const UINT blockColumns = (mipWidth + 3u) / 4u;
                const UINT blockRows = (mipHeight + 3u) / 4u;
                const std::size_t blockBytes = static_cast<std::size_t>(blockColumns) * blockRows * 8u;
                DdsTextureData::Mip mip{};
                mip.width = mipWidth;
                mip.height = mipHeight;
                mip.blocks.resize(blockBytes);
                file.read(reinterpret_cast<char*>(mip.blocks.data()), static_cast<std::streamsize>(blockBytes));
                if (!file)
                {
                    outError = "Failed to read DDS texture payload: " + texturePath.generic_string();
                    return false;
                }

                outTexture.mips.push_back(std::move(mip));
                mipWidth = std::max(1u, mipWidth / 2u);
                mipHeight = std::max(1u, mipHeight / 2u);
            }

            outTexture.width = width;
            outTexture.height = height;
            outTexture.format = srgb ? DXGI_FORMAT_BC1_UNORM_SRGB : DXGI_FORMAT_BC1_UNORM;
            return true;
        }

        bool CreateCompressedTexture(
            const DdsTextureData& texture,
            ComPtr<ID3D12Resource>& outTexture,
            D3D12_CPU_DESCRIPTOR_HANDLE srvCpu,
            std::string& outError)
        {
            if (texture.mips.empty() || texture.width == 0 || texture.height == 0)
            {
                outError = "Invalid compressed texture payload.";
                return false;
            }

            D3D12_HEAP_PROPERTIES defaultHeap{};
            defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

            D3D12_RESOURCE_DESC textureDesc{};
            textureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            textureDesc.Width = texture.width;
            textureDesc.Height = texture.height;
            textureDesc.DepthOrArraySize = 1;
            textureDesc.MipLevels = static_cast<UINT16>(std::min<std::size_t>(texture.mips.size(), std::numeric_limits<UINT16>::max()));
            textureDesc.Format = texture.format;
            textureDesc.SampleDesc.Count = 1;
            textureDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &defaultHeap,
                    D3D12_HEAP_FLAG_NONE,
                    &textureDesc,
                    D3D12_RESOURCE_STATE_COPY_DEST,
                    nullptr,
                    IID_PPV_ARGS(&outTexture)),
                "Failed to create compressed texture resource.");

            UINT64 uploadBytes = 0;
            const UINT mipCount = static_cast<UINT>(texture.mips.size());
            std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(mipCount);
            std::vector<UINT> numRows(mipCount);
            std::vector<UINT64> rowBytes(mipCount);
            device_->GetCopyableFootprints(&textureDesc, 0, mipCount, 0, footprints.data(), numRows.data(), rowBytes.data(), &uploadBytes);

            D3D12_HEAP_PROPERTIES uploadHeap{};
            uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

            D3D12_RESOURCE_DESC uploadDesc{};
            uploadDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            uploadDesc.Width = uploadBytes;
            uploadDesc.Height = 1;
            uploadDesc.DepthOrArraySize = 1;
            uploadDesc.MipLevels = 1;
            uploadDesc.SampleDesc.Count = 1;
            uploadDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

            ComPtr<ID3D12Resource> uploadResource;
            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &uploadHeap,
                    D3D12_HEAP_FLAG_NONE,
                    &uploadDesc,
                    D3D12_RESOURCE_STATE_GENERIC_READ,
                    nullptr,
                    IID_PPV_ARGS(&uploadResource)),
                "Failed to create compressed texture upload buffer.");

            std::uint8_t* mapped = nullptr;
            ThrowIfFailed(uploadResource->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "Failed to map compressed texture upload buffer.");
            for (UINT mipIndex = 0; mipIndex < mipCount; ++mipIndex)
            {
                const DdsTextureData::Mip& mip = texture.mips[mipIndex];
                const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& footprint = footprints[mipIndex];
                const std::size_t sourceRowBytes = static_cast<std::size_t>((mip.width + 3u) / 4u) * 8u;
                for (UINT row = 0; row < numRows[mipIndex]; ++row)
                {
                    const std::uint8_t* sourceRow = mip.blocks.data() + static_cast<std::size_t>(row) * sourceRowBytes;
                    std::uint8_t* destinationRow = mapped + footprint.Offset + static_cast<std::size_t>(row) * footprint.Footprint.RowPitch;
                    std::memcpy(destinationRow, sourceRow, sourceRowBytes);
                }
            }
            uploadResource->Unmap(0, nullptr);

            for (UINT mipIndex = 0; mipIndex < mipCount; ++mipIndex)
            {
                D3D12_TEXTURE_COPY_LOCATION destination{};
                destination.pResource = outTexture.Get();
                destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                destination.SubresourceIndex = mipIndex;

                D3D12_TEXTURE_COPY_LOCATION source{};
                source.pResource = uploadResource.Get();
                source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                source.PlacedFootprint = footprints[mipIndex];

                commandList_->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
            }
            const D3D12_RESOURCE_BARRIER toShaderResource = TransitionBarrier(outTexture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            commandList_->ResourceBarrier(1, &toShaderResource);

            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format = texture.format;
            srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.Texture2D.MostDetailedMip = 0;
            srvDesc.Texture2D.MipLevels = mipCount;
            srvDesc.Texture2D.PlaneSlice = 0;
            srvDesc.Texture2D.ResourceMinLODClamp = 0.0f;
            device_->CreateShaderResourceView(outTexture.Get(), &srvDesc, srvCpu);

            frameUploadGarbage_[frameIndex_].push_back(uploadResource);
            return true;
        }

        void CreateSolidColorTexture(
            const std::array<std::uint8_t, 4>& color,
            ComPtr<ID3D12Resource>& outTexture,
            D3D12_CPU_DESCRIPTOR_HANDLE& outCpu,
            D3D12_GPU_DESCRIPTOR_HANDLE& outGpu,
            bool srgb)
        {
            if (outCpu.ptr == 0)
            {
                sceneDescriptorAllocator_.Allocate(&outCpu, &outGpu);
            }

            std::string errorMessage;
            if (!CreateTextureFromPixels(color.data(), 1, 1, srgb, outTexture, outCpu, errorMessage))
            {
                throw std::runtime_error(errorMessage.empty() ? "Failed to create fallback texture." : errorMessage);
            }
        }

        void EnsureDefaultTextures()
        {
            if (defaultWhiteTexture_.Get() != nullptr
                && defaultBlackTexture_.Get() != nullptr
                && defaultNormalTexture_.Get() != nullptr)
            {
                return;
            }

            CreateSolidColorTexture({ 255, 255, 255, 255 }, defaultWhiteTexture_, defaultWhiteTextureSrvCpu_, defaultWhiteTextureSrv_, true);
            CreateSolidColorTexture({ 0, 0, 0, 255 }, defaultBlackTexture_, defaultBlackTextureSrvCpu_, defaultBlackTextureSrv_, false);
            CreateSolidColorTexture({ 128, 128, 255, 255 }, defaultNormalTexture_, defaultNormalTextureSrvCpu_, defaultNormalTextureSrv_, false);
            RegisterSceneDependencyChange();
        }

        bool CreateBufferResource(
            const void* sourceData,
            UINT64 sizeBytes,
            D3D12_RESOURCE_STATES finalState,
            ComPtr<ID3D12Resource>& outResource)
        {
            if (sourceData == nullptr || sizeBytes == 0)
            {
                return false;
            }

            D3D12_HEAP_PROPERTIES defaultHeap{};
            defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;

            D3D12_RESOURCE_DESC defaultDesc{};
            defaultDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            defaultDesc.Width = sizeBytes;
            defaultDesc.Height = 1;
            defaultDesc.DepthOrArraySize = 1;
            defaultDesc.MipLevels = 1;
            defaultDesc.SampleDesc.Count = 1;
            defaultDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &defaultHeap,
                    D3D12_HEAP_FLAG_NONE,
                    &defaultDesc,
                    D3D12_RESOURCE_STATE_COPY_DEST,
                    nullptr,
                    IID_PPV_ARGS(&outResource)),
                "Failed to create GPU buffer.");

            D3D12_HEAP_PROPERTIES uploadHeap{};
            uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

            ComPtr<ID3D12Resource> uploadResource;
            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &uploadHeap,
                    D3D12_HEAP_FLAG_NONE,
                    &defaultDesc,
                    D3D12_RESOURCE_STATE_GENERIC_READ,
                    nullptr,
                    IID_PPV_ARGS(&uploadResource)),
                "Failed to create upload buffer.");

            std::uint8_t* mapped = nullptr;
            ThrowIfFailed(uploadResource->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "Failed to map upload buffer.");
            std::memcpy(mapped, sourceData, static_cast<std::size_t>(sizeBytes));
            uploadResource->Unmap(0, nullptr);

            commandList_->CopyBufferRegion(outResource.Get(), 0, uploadResource.Get(), 0, sizeBytes);
            const D3D12_RESOURCE_BARRIER barrier = TransitionBarrier(outResource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, finalState);
            commandList_->ResourceBarrier(1, &barrier);
            frameUploadGarbage_[frameIndex_].push_back(uploadResource);
            return true;
        }

        void EnsureBuiltInMeshes()
        {
            if (cubeMesh_.indexCount > 0)
            {
                return;
            }

            static constexpr std::array<std::array<float, 2>, 4> faceUvs
            {
                std::array<float, 2>{ 0.0f, 1.0f },
                std::array<float, 2>{ 0.0f, 0.0f },
                std::array<float, 2>{ 1.0f, 0.0f },
                std::array<float, 2>{ 1.0f, 1.0f }
            };

            static constexpr std::array<Vec3f, 6> faceTangents
            {
                Vec3f{ 1.0f, 0.0f, 0.0f },
                Vec3f{ -1.0f, 0.0f, 0.0f },
                Vec3f{ 0.0f, 0.0f, 1.0f },
                Vec3f{ 0.0f, 0.0f, -1.0f },
                Vec3f{ 1.0f, 0.0f, 0.0f },
                Vec3f{ 1.0f, 0.0f, 0.0f }
            };

            std::vector<GpuMeshVertex> vertices;
            std::vector<std::uint32_t> indices;
            vertices.reserve(24);
            indices.reserve(36);

            cubeMeshBounds_ = Bounds3f{};
            for (std::size_t faceIndex = 0; faceIndex < kCubeFaces.size(); ++faceIndex)
            {
                const auto& face = kCubeFaces[faceIndex];
                const Vec3f faceNormal = kCubeFaceNormals[faceIndex];
                const Vec3f faceTangent = faceTangents[faceIndex];
                const std::uint32_t baseVertex = static_cast<std::uint32_t>(vertices.size());

                for (std::size_t cornerIndex = 0; cornerIndex < face.size(); ++cornerIndex)
                {
                    const Vec3f position = kUnitCubeCorners[static_cast<std::size_t>(face[cornerIndex])];
                    ExpandBounds(cubeMeshBounds_, position);

                    GpuMeshVertex vertex{};
                    vertex.position = { position.x, position.y, position.z };
                    vertex.normal = { faceNormal.x, faceNormal.y, faceNormal.z };
                    vertex.tangent = { faceTangent.x, faceTangent.y, faceTangent.z, 1.0f };
                    vertex.uv = faceUvs[cornerIndex];
                    vertices.push_back(vertex);
                }

                indices.push_back(baseVertex + 0);
                indices.push_back(baseVertex + 1);
                indices.push_back(baseVertex + 2);
                indices.push_back(baseVertex + 0);
                indices.push_back(baseVertex + 2);
                indices.push_back(baseVertex + 3);
            }

            CreateBufferResource(vertices.data(), static_cast<UINT64>(vertices.size()) * sizeof(GpuMeshVertex), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, cubeMesh_.vertexBuffer);
            CreateBufferResource(indices.data(), static_cast<UINT64>(indices.size()) * sizeof(std::uint32_t), D3D12_RESOURCE_STATE_INDEX_BUFFER, cubeMesh_.indexBuffer);
            cubeMesh_.vertexBufferView.BufferLocation = cubeMesh_.vertexBuffer->GetGPUVirtualAddress();
            cubeMesh_.vertexBufferView.StrideInBytes = sizeof(GpuMeshVertex);
            cubeMesh_.vertexBufferView.SizeInBytes = static_cast<UINT>(vertices.size() * sizeof(GpuMeshVertex));
            cubeMesh_.indexBufferView.BufferLocation = cubeMesh_.indexBuffer->GetGPUVirtualAddress();
            cubeMesh_.indexBufferView.Format = DXGI_FORMAT_R32_UINT;
            cubeMesh_.indexBufferView.SizeInBytes = static_cast<UINT>(indices.size() * sizeof(std::uint32_t));
            cubeMesh_.indexCount = static_cast<UINT>(indices.size());
            cubeMesh_.materialIndex = 0;
            cubeMesh_.localBounds = cubeMeshBounds_;
            RegisterSceneDependencyChange();
        }

        std::filesystem::path ResolveImportedTexturePath(
            const std::filesystem::path& contentRoot,
            const std::filesystem::path& meshPath,
            const std::filesystem::path& candidate) const
        {
            if (candidate.empty())
            {
                return {};
            }

            std::error_code ec;
            if (std::filesystem::exists(candidate, ec) && !ec)
            {
                return candidate.lexically_normal();
            }

            const std::filesystem::path meshSibling = meshPath.parent_path() / candidate;
            ec.clear();
            if (std::filesystem::exists(meshSibling, ec) && !ec)
            {
                return meshSibling.lexically_normal();
            }

            const std::filesystem::path meshSiblingByFileName = meshPath.parent_path() / candidate.filename();
            ec.clear();
            if (std::filesystem::exists(meshSiblingByFileName, ec) && !ec)
            {
                return meshSiblingByFileName.lexically_normal();
            }

            const std::filesystem::path contentCandidate = contentRoot / candidate.filename();
            ec.clear();
            if (!contentRoot.empty() && std::filesystem::exists(contentCandidate, ec) && !ec)
            {
                return contentCandidate.lexically_normal();
            }

            return {};
        }

        bool EnsureTextureLoaded(const std::filesystem::path& texturePath, bool srgb)
        {
            if (texturePath.empty())
            {
                return false;
            }

            const std::filesystem::path loadPath = ResolveOptimizedTexturePath(texturePath);

            const std::string key = NormalizeAssetKey(loadPath) + (srgb ? "|srgb" : "|linear");
            TextureCacheEntry& entry = textureCache_[key];
            if (entry.loaded
                && entry.hasTimestamp
                && !entry.dirty)
            {
                entry.lastUsedFrame = textureStreamingFrame_;
                entry.lastUsedTickMs = textureStreamingTickMs_;
                return true;
            }
            if (!entry.dirty && !entry.loaded)
            {
                return false;
            }

            std::error_code ec;
            const std::filesystem::file_time_type lastWriteTime = std::filesystem::last_write_time(loadPath, ec);
            if (ec)
            {
                entry.dirty = false;
                entry.error = "Failed to stat texture: " + loadPath.generic_string();
                return false;
            }

            if (entry.loaded && entry.hasTimestamp && entry.lastWriteTime == lastWriteTime)
            {
                entry.lastUsedFrame = textureStreamingFrame_;
                entry.lastUsedTickMs = textureStreamingTickMs_;
                entry.lastValidatedFrame = textureStreamingTickMs_;
                entry.dirty = false;
                return true;
            }

            std::vector<std::uint8_t> pixels;
            UINT width = 0;
            UINT height = 0;
            std::string errorMessage;

            if (!entry.descriptorAllocated)
            {
                sceneDescriptorAllocator_.Allocate(&entry.srvCpu, &entry.srvGpu);
                entry.descriptorAllocated = true;
            }

            static constexpr std::array<std::string_view, 1> kDdsExtension{ ".dds" };
            if (PathExtensionIsAny(loadPath, kDdsExtension))
            {
                DdsTextureData ddsTexture;
                if (!LoadDdsDxt1(loadPath, srgb, ddsTexture, errorMessage)
                    || !CreateCompressedTexture(ddsTexture, entry.resource, entry.srvCpu, errorMessage))
                {
                    entry.loaded = false;
                    entry.dirty = false;
                    entry.error = errorMessage;
                    return false;
                }
                width = ddsTexture.width;
                height = ddsTexture.height;
                entry.mipCount = static_cast<UINT>(ddsTexture.mips.size());
                entry.format = ddsTexture.format;
                entry.estimatedBytes = 0;
                for (const DdsTextureData::Mip& mip : ddsTexture.mips)
                {
                    entry.estimatedBytes += static_cast<std::uint64_t>(mip.blocks.size());
                }
            }
            else if (!LoadImageRgba8(loadPath, pixels, width, height, errorMessage)
                || !CreateTextureFromPixels(pixels.data(), width, height, srgb, entry.resource, entry.srvCpu, errorMessage))
            {
                ReleaseTextureCacheEntryAllocation(entry);
                entry.loaded = false;
                entry.dirty = false;
                entry.error = errorMessage;
                return false;
            }
            else
            {
                entry.mipCount = 1;
                entry.format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
                entry.estimatedBytes = static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * 4ull;
            }

            entry.absolutePath = loadPath;
            entry.lastWriteTime = lastWriteTime;
            entry.hasTimestamp = true;
            entry.loaded = true;
            entry.width = width;
            entry.height = height;
            entry.lastUsedFrame = textureStreamingFrame_;
            entry.lastUsedTickMs = textureStreamingTickMs_;
            entry.lastValidatedFrame = textureStreamingTickMs_;
            entry.dirty = false;
            entry.srgb = srgb;
            entry.error.clear();
            textureAssetValidationDirty_ = false;
            RegisterSceneDependencyChange();
            return true;
        }

        D3D12_GPU_DESCRIPTOR_HANDLE DefaultTextureForSemantic(TextureSemantic semantic) const
        {
            switch (semantic)
            {
            case TextureSemantic::BaseColor:
            case TextureSemantic::Roughness:
            case TextureSemantic::Specular:
                return defaultWhiteTextureSrv_;
            case TextureSemantic::Normal:
                return defaultNormalTextureSrv_;
            case TextureSemantic::Metallic:
            default:
                return defaultBlackTextureSrv_;
            }
        }

        const std::string& MaterialTexturePathForSemantic(const MaterialState& material, TextureSemantic semantic) const
        {
            switch (semantic)
            {
            case TextureSemantic::BaseColor:
                return material.baseColorTexture;
            case TextureSemantic::Normal:
                return material.normalTexture;
            case TextureSemantic::Metallic:
                return material.metallicTexture;
            case TextureSemantic::Roughness:
                return material.roughnessTexture;
            case TextureSemantic::Specular:
            default:
                return material.specularTexture;
            }
        }

        D3D12_GPU_DESCRIPTOR_HANDLE ResolveMaterialTexture(
            const std::filesystem::path& contentRoot,
            const std::filesystem::path& meshPath,
            const CachedMeshMaterial* material,
            TextureSemantic semantic,
            bool srgb)
        {
            if (material == nullptr)
            {
                return DefaultTextureForSemantic(semantic);
            }

            std::filesystem::path candidate;
            switch (semantic)
            {
            case TextureSemantic::BaseColor:
                candidate = material->baseColorTexture;
                break;
            case TextureSemantic::Normal:
                candidate = material->normalTexture;
                break;
            case TextureSemantic::Metallic:
                candidate = material->metallicTexture;
                break;
            case TextureSemantic::Roughness:
                candidate = material->roughnessTexture;
                break;
            case TextureSemantic::Specular:
                candidate = material->specularTexture;
                break;
            }

            const std::filesystem::path resolvedPath = ResolveImportedTexturePath(contentRoot, meshPath, candidate);
            if (resolvedPath.empty() || !EnsureTextureLoaded(resolvedPath, srgb))
            {
                return DefaultTextureForSemantic(semantic);
            }

            const std::filesystem::path loadedPath = ResolveOptimizedTexturePath(resolvedPath);
            const std::string key = NormalizeAssetKey(loadedPath) + (srgb ? "|srgb" : "|linear");
            const auto it = textureCache_.find(key);
            if (it == textureCache_.end())
            {
                return DefaultTextureForSemantic(semantic);
            }

            return it->second.srvGpu;
        }

        D3D12_GPU_DESCRIPTOR_HANDLE ResolveExplicitMaterialTexture(
            const std::filesystem::path& contentRoot,
            const MaterialState& material,
            TextureSemantic semantic,
            bool srgb)
        {
            const std::string& texturePath = MaterialTexturePathForSemantic(material, semantic);
            if (texturePath.empty())
            {
                return {};
            }

            const std::filesystem::path resolvedPath = ResolveProjectAssetPath(contentRoot, texturePath);
            if (resolvedPath.empty() || !EnsureTextureLoaded(resolvedPath, srgb))
            {
                return {};
            }

            const std::filesystem::path loadedPath = ResolveOptimizedTexturePath(resolvedPath);
            const std::string key = NormalizeAssetKey(loadedPath) + (srgb ? "|srgb" : "|linear");
            const auto it = textureCache_.find(key);
            return it != textureCache_.end() ? it->second.srvGpu : D3D12_GPU_DESCRIPTOR_HANDLE{};
        }

        D3D12_GPU_DESCRIPTOR_HANDLE ResolveNodeTexture(
            const std::filesystem::path& contentRoot,
            const std::filesystem::path& meshPath,
            const CachedMeshMaterial* meshMaterial,
            const MaterialState& material,
            TextureSemantic semantic,
            bool srgb)
        {
            if (!material.shaderPath.empty())
            {
                D3D12_GPU_DESCRIPTOR_HANDLE shaderHandle = ResolveShaderTextureOverride(contentRoot, material.shaderPath, semantic, srgb);
                if (shaderHandle.ptr != 0)
                {
                    return shaderHandle;
                }

                return DefaultTextureForSemantic(semantic);
            }

            D3D12_GPU_DESCRIPTOR_HANDLE handle = ResolveExplicitMaterialTexture(contentRoot, material, semantic, srgb);
            if (handle.ptr != 0)
            {
                return handle;
            }

            if (meshMaterial != nullptr)
            {
                return ResolveMaterialTexture(contentRoot, meshPath, meshMaterial, semantic, srgb);
            }

            return DefaultTextureForSemantic(semantic);
        }

        const char* TextureSemanticSearchNeedle(TextureSemantic semantic) const
        {
            switch (semantic)
            {
            case TextureSemantic::BaseColor:
                return "basecolor";
            case TextureSemantic::Normal:
                return "normal";
            case TextureSemantic::Metallic:
                return "metal";
            case TextureSemantic::Roughness:
                return "rough";
            case TextureSemantic::Specular:
                return "specular";
            default:
                return "";
            }
        }

        std::string MaterialTextureFolderNameFromShader(const std::string& shaderPath) const
        {
            std::string stem = std::filesystem::path(shaderPath).stem().generic_string();
            const std::string lowered = ToLowerAsciiCopy(stem);
            if (lowered.rfind("m_", 0) == 0 && stem.size() > 2)
            {
                stem = stem.substr(2);
            }
            else if (lowered.rfind("mat_", 0) == 0 && stem.size() > 4)
            {
                stem = stem.substr(4);
            }
            return stem;
        }

        D3D12_GPU_DESCRIPTOR_HANDLE ResolveShaderTextureOverride(
            const std::filesystem::path& contentRoot,
            const std::string& shaderPath,
            TextureSemantic semantic,
            bool srgb)
        {
            if (contentRoot.empty() || shaderPath.empty())
            {
                return {};
            }

            const std::string textureFolderName = MaterialTextureFolderNameFromShader(shaderPath);
            if (textureFolderName.empty())
            {
                return {};
            }

            const std::filesystem::path textureDirectory = contentRoot / "Textures" / textureFolderName;
            const std::string needle = TextureSemanticSearchNeedle(semantic);
            if (needle.empty())
            {
                return {};
            }

            constexpr std::uint64_t kOverrideValidationIntervalMs = 1000u;
            const std::string overrideCacheKey = NormalizeAssetKey(textureDirectory) + "|" + needle;
            auto overrideCacheIt = shaderTextureOverrideCache_.find(overrideCacheKey);
            if (overrideCacheIt != shaderTextureOverrideCache_.end()
                && overrideCacheIt->second.lastValidatedFrame + kOverrideValidationIntervalMs > textureStreamingTickMs_)
            {
                if (!overrideCacheIt->second.found)
                {
                    return {};
                }

                // The override cache confirmed this path is valid within the current
                // validation window. The texture is already resident — look it up
                // directly rather than calling EnsureTextureLoaded (which would stat
                // the file again, defeating the purpose of the validation window).
                const std::filesystem::path& cachedPath = overrideCacheIt->second.resolvedPath;
                const std::filesystem::path loadedPath = ResolveOptimizedTexturePath(cachedPath);
                const std::string key = NormalizeAssetKey(loadedPath) + (srgb ? "|srgb" : "|linear");
                const auto cacheIt = textureCache_.find(key);
                if (cacheIt != textureCache_.end() && cacheIt->second.loaded)
                {
                    return cacheIt->second.srvGpu;
                }
                // Texture was evicted from the streaming cache; fall through to
                // re-resolve so it gets reloaded this frame.
            }

            std::error_code ec;
            if (!std::filesystem::exists(textureDirectory, ec) || !std::filesystem::is_directory(textureDirectory, ec))
            {
                shaderTextureOverrideCache_[overrideCacheKey] = ShaderTextureOverrideCacheEntry{ {}, {}, false, false, textureStreamingTickMs_ };
                return {};
            }

            ec.clear();
            std::filesystem::file_time_type directoryWriteTime = std::filesystem::last_write_time(textureDirectory, ec);
            const bool hasDirectoryTimestamp = !ec;
            if (ec)
            {
                ec.clear();
            }

            if (overrideCacheIt != shaderTextureOverrideCache_.end()
                && overrideCacheIt->second.hasDirectoryTimestamp == hasDirectoryTimestamp
                && (!hasDirectoryTimestamp || overrideCacheIt->second.directoryWriteTime == directoryWriteTime))
            {
                overrideCacheIt->second.lastValidatedFrame = textureStreamingTickMs_;
                if (!overrideCacheIt->second.found)
                {
                    return {};
                }

                // Directory has not changed — texture path is still valid. Look up
                // directly in the texture cache instead of calling EnsureTextureLoaded.
                const std::filesystem::path& cachedPath = overrideCacheIt->second.resolvedPath;
                const std::filesystem::path loadedPath = ResolveOptimizedTexturePath(cachedPath);
                const std::string key = NormalizeAssetKey(loadedPath) + (srgb ? "|srgb" : "|linear");
                const auto cacheIt = textureCache_.find(key);
                if (cacheIt != textureCache_.end() && cacheIt->second.loaded)
                {
                    return cacheIt->second.srvGpu;
                }
                // Texture evicted; fall through to reload it.
                if (!EnsureTextureLoaded(cachedPath, srgb))
                {
                    return {};
                }
                const auto reloadedIt = textureCache_.find(key);
                return reloadedIt != textureCache_.end() ? reloadedIt->second.srvGpu : D3D12_GPU_DESCRIPTOR_HANDLE{};
            }

            std::vector<std::filesystem::path> candidates;
            for (std::filesystem::directory_iterator it(textureDirectory, std::filesystem::directory_options::skip_permission_denied, ec), end;
                it != end && !ec;
                it.increment(ec))
            {
                const std::filesystem::directory_entry& entry = *it;
                if (!entry.is_regular_file(ec) || ec)
                {
                    ec.clear();
                    continue;
                }

                const std::string extension = ToLowerAsciiCopy(entry.path().extension().generic_string());
                if (extension != ".png" && extension != ".jpg" && extension != ".jpeg" && extension != ".tga" && extension != ".dds")
                {
                    continue;
                }

                const std::string fileName = ToLowerAsciiCopy(entry.path().filename().generic_string());
                if (fileName.find(needle) != std::string::npos)
                {
                    candidates.push_back(entry.path().lexically_normal());
                }
            }

            if (candidates.empty())
            {
                shaderTextureOverrideCache_[overrideCacheKey] = ShaderTextureOverrideCacheEntry{ {}, directoryWriteTime, hasDirectoryTimestamp, false, textureStreamingTickMs_ };
                return {};
            }

            std::sort(candidates.begin(), candidates.end());
            const std::filesystem::path& resolvedPath = candidates.front();
            shaderTextureOverrideCache_[overrideCacheKey] = ShaderTextureOverrideCacheEntry{ resolvedPath, directoryWriteTime, hasDirectoryTimestamp, true, textureStreamingTickMs_ };
            if (!EnsureTextureLoaded(resolvedPath, srgb))
            {
                return {};
            }

            const std::filesystem::path loadedPath = ResolveOptimizedTexturePath(resolvedPath);
            const std::string key = NormalizeAssetKey(loadedPath) + (srgb ? "|srgb" : "|linear");
            const auto cacheIt = textureCache_.find(key);
            return cacheIt != textureCache_.end() ? cacheIt->second.srvGpu : D3D12_GPU_DESCRIPTOR_HANDLE{};
        }

        bool EnsureMeshLoaded(const std::filesystem::path& meshPath)
        {
            if (meshPath.empty())
            {
                return false;
            }

            // Same pattern as EnsureTextureLoaded: check the validation window before
            // touching the filesystem so we don't stat the file every frame.
            constexpr std::uint64_t kMeshValidationIntervalMs = 1000u;
            MeshCacheEntry& entry = meshCache_[NormalizeAssetKey(meshPath)];
            if (entry.loaded
                && entry.hasTimestamp
                && entry.lastValidatedFrame + kMeshValidationIntervalMs > textureStreamingTickMs_)
            {
                return true;
            }

            std::error_code ec;
            const std::filesystem::file_time_type lastWriteTime = std::filesystem::last_write_time(meshPath, ec);
            if (ec)
            {
                return false;
            }

            if (entry.loaded && entry.hasTimestamp && entry.lastWriteTime == lastWriteTime)
            {
                entry.lastValidatedFrame = textureStreamingTickMs_;
                return true;
            }

            Neo::Assets::ImportedModel importedModel;
            std::string errorMessage;
            if (!Neo::Assets::LoadModel(meshPath, importedModel, errorMessage))
            {
                entry.loaded = false;
                entry.error = errorMessage;
                return false;
            }

            entry.absolutePath = meshPath;
            entry.lastWriteTime = lastWriteTime;
            entry.hasTimestamp = true;
            entry.lastValidatedFrame = textureStreamingTickMs_;
            entry.error.clear();
            entry.loaded = true;
            entry.localBounds = Bounds3f{};
            entry.materials.clear();
            entry.submeshes.clear();
            entry.pickSubmeshes.clear();
            entry.selectionOutlinePoints.clear();
            entry.materials.reserve(importedModel.materials.size());
            entry.submeshes.reserve(importedModel.submeshes.size());
            entry.pickSubmeshes.reserve(importedModel.submeshes.size());
            entry.selectionOutlinePoints.reserve(kMaxSelectionMeshOutlinePoints);

            for (const Neo::Assets::ImportedMaterial& importedMaterial : importedModel.materials)
            {
                CachedMeshMaterial material{};
                material.baseColorTexture = importedMaterial.textures.baseColor;
                material.normalTexture = importedMaterial.textures.normal;
                material.metallicTexture = importedMaterial.textures.metallic;
                material.roughnessTexture = importedMaterial.textures.roughness;
                material.specularTexture = importedMaterial.textures.specular;
                entry.materials.push_back(std::move(material));
            }

            for (const Neo::Assets::ImportedSubmesh& importedSubmesh : importedModel.submeshes)
            {
                if (importedSubmesh.vertices.empty() || importedSubmesh.indices.empty())
                {
                    continue;
                }

                std::vector<std::uint32_t> indices = importedSubmesh.indices;

                GpuSubmesh gpuSubmesh{};
                gpuSubmesh.materialIndex = importedSubmesh.materialIndex;
                gpuSubmesh.localBounds = Bounds3f{};

                CpuPickSubmesh pickSubmesh{};
                pickSubmesh.positions.reserve(importedSubmesh.vertices.size());

                for (const Neo::Assets::ImportedVertex& importedVertex : importedSubmesh.vertices)
                {
                    const Vec3f position{ importedVertex.position[0], importedVertex.position[1], importedVertex.position[2] };
                    ExpandBounds(gpuSubmesh.localBounds, position);
                    ExpandBounds(pickSubmesh.localBounds, position);
                    ExpandBounds(entry.localBounds, position);
                    pickSubmesh.positions.push_back(position);
                }

                const std::size_t remainingOutlinePoints = kMaxSelectionMeshOutlinePoints > entry.selectionOutlinePoints.size()
                    ? kMaxSelectionMeshOutlinePoints - entry.selectionOutlinePoints.size()
                    : 0;
                if (remainingOutlinePoints > 0 && !importedSubmesh.vertices.empty())
                {
                    const std::size_t pointStride = std::max<std::size_t>(1, importedSubmesh.vertices.size() / remainingOutlinePoints);
                    for (std::size_t vertexIndex = 0;
                        vertexIndex < importedSubmesh.vertices.size() && entry.selectionOutlinePoints.size() < kMaxSelectionMeshOutlinePoints;
                        vertexIndex += pointStride)
                    {
                        const Neo::Assets::ImportedVertex& vertex = importedSubmesh.vertices[vertexIndex];
                        entry.selectionOutlinePoints.push_back(Vec3f{
                            vertex.position[0],
                            vertex.position[1],
                            vertex.position[2] });
                    }
                }

                CreateBufferResource(importedSubmesh.vertices.data(), static_cast<UINT64>(importedSubmesh.vertices.size()) * sizeof(Neo::Assets::ImportedVertex), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, gpuSubmesh.vertexBuffer);
                CreateBufferResource(indices.data(), static_cast<UINT64>(indices.size()) * sizeof(std::uint32_t), D3D12_RESOURCE_STATE_INDEX_BUFFER, gpuSubmesh.indexBuffer);
                gpuSubmesh.vertexBufferView.BufferLocation = gpuSubmesh.vertexBuffer->GetGPUVirtualAddress();
                gpuSubmesh.vertexBufferView.StrideInBytes = sizeof(Neo::Assets::ImportedVertex);
                gpuSubmesh.vertexBufferView.SizeInBytes = static_cast<UINT>(importedSubmesh.vertices.size() * sizeof(Neo::Assets::ImportedVertex));
                gpuSubmesh.indexBufferView.BufferLocation = gpuSubmesh.indexBuffer->GetGPUVirtualAddress();
                gpuSubmesh.indexBufferView.Format = DXGI_FORMAT_R32_UINT;
                gpuSubmesh.indexBufferView.SizeInBytes = static_cast<UINT>(indices.size() * sizeof(std::uint32_t));
                gpuSubmesh.indexCount = static_cast<UINT>(indices.size());
                pickSubmesh.indices = std::move(indices);
                entry.pickSubmeshes.push_back(std::move(pickSubmesh));
                entry.submeshes.push_back(std::move(gpuSubmesh));
            }

            RegisterSceneDependencyChange();
            return !entry.submeshes.empty();
        }

        std::string BuildMaterialPixelShaderSource(std::string_view userShaderSource) const
        {
            std::string upgradedUserShader(userShaderSource);
            auto replaceAll = [](std::string& text, std::string_view from, std::string_view to)
                {
                    std::size_t position = 0;
                    while ((position = text.find(from, position)) != std::string::npos)
                    {
                        text.replace(position, from.size(), to);
                        position += to.size();
                    }
                };

            // Keep existing material shaders usable when they still call `fooTexture.Sample(materialSampler, uv)`.
            replaceAll(upgradedUserShader, "baseColorTexture.Sample(materialSampler,", "SampleBaseColorTexture(");
            replaceAll(upgradedUserShader, "baseColorTexture.Sample(materialSampler, ", "SampleBaseColorTexture(");
            replaceAll(upgradedUserShader, "normalTexture.Sample(materialSampler,", "SampleNormalTexture(");
            replaceAll(upgradedUserShader, "normalTexture.Sample(materialSampler, ", "SampleNormalTexture(");
            replaceAll(upgradedUserShader, "metallicTexture.Sample(materialSampler,", "SampleMetallicTexture(");
            replaceAll(upgradedUserShader, "metallicTexture.Sample(materialSampler, ", "SampleMetallicTexture(");
            replaceAll(upgradedUserShader, "roughnessTexture.Sample(materialSampler,", "SampleRoughnessTexture(");
            replaceAll(upgradedUserShader, "roughnessTexture.Sample(materialSampler, ", "SampleRoughnessTexture(");
            replaceAll(upgradedUserShader, "specularTexture.Sample(materialSampler,", "SampleSpecularTexture(");
            replaceAll(upgradedUserShader, "specularTexture.Sample(materialSampler, ", "SampleSpecularTexture(");

            std::string source = R"(
cbuffer SceneFrameConstants : register(b0)
{
    float4x4 viewProj;
    float4 cameraPosition;
};

cbuffer ObjectConstants : register(b1)
{
    float4x4 model;
    float4x4 normalMatrix;
    uint4 textureDescriptorIndices0;
    uint4 textureDescriptorIndices1;
};

Texture2D materialTextures[)";
            source += std::to_string(kBindlessTextureDescriptorCount);
            source += R"(] : register(t0);
SamplerState materialSampler : register(s0);

uint ClampTextureDescriptorIndex(uint index)
{
    return min(index, )";
            source += std::to_string(kBindlessTextureDescriptorCount - 1);
            source += R"(u);
}

float4 SampleMaterialTexture(uint descriptorIndex, float2 uv)
{
    return materialTextures[ClampTextureDescriptorIndex(descriptorIndex)].Sample(materialSampler, uv);
}

float4 SampleBaseColorTexture(float2 uv)
{
    return SampleMaterialTexture(textureDescriptorIndices0.x, uv);
}

float4 SampleNormalTexture(float2 uv)
{
    return SampleMaterialTexture(textureDescriptorIndices0.y, uv);
}

float4 SampleMetallicTexture(float2 uv)
{
    return SampleMaterialTexture(textureDescriptorIndices0.z, uv);
}

float4 SampleRoughnessTexture(float2 uv)
{
    return SampleMaterialTexture(textureDescriptorIndices0.w, uv);
}

float4 SampleSpecularTexture(float2 uv)
{
    return SampleMaterialTexture(textureDescriptorIndices1.x, uv);
}

struct VSOutput
{
    float4 position : SV_Position;
    float3 worldPosition : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float4 worldTangent : TEXCOORD2;
    float2 uv : TEXCOORD3;
};

struct MaterialInput
{
    float3 worldPosition;
    float3 worldNormal;
    float3 worldTangent;
    float tangentSign;
    float2 uv;
};

struct MaterialSurface
{
    float3 baseColor;
    float3 normal;
    float roughness;
    float metallic;
    float specular;
};

float3x3 BuildTangentBasis(float3 normal, float3 tangent, float tangentSign)
{
    float3 safeTangent = normalize(tangent - normal * dot(normal, tangent));
    float3 bitangent = normalize(cross(normal, safeTangent)) * tangentSign;
    return float3x3(safeTangent, bitangent, normal);
}

MaterialSurface DefaultMaterialSurface(MaterialInput input)
{
    MaterialSurface surface;
    float4 baseColorSample = SampleBaseColorTexture(input.uv);
    float3 normalSample = SampleNormalTexture(input.uv).xyz * 2.0 - 1.0;
    float metallicSample = SampleMetallicTexture(input.uv).r;
    float roughnessSample = SampleRoughnessTexture(input.uv).r;
    float specularSample = SampleSpecularTexture(input.uv).r;

    float3x3 tangentBasis = BuildTangentBasis(normalize(input.worldNormal), normalize(input.worldTangent), input.tangentSign);
    surface.baseColor = baseColorSample.rgb;
    surface.normal = normalize(mul(normalSample, tangentBasis));
    surface.roughness = roughnessSample;
    surface.metallic = metallicSample;
    surface.specular = specularSample;
    return surface;
}

)";
            source += upgradedUserShader;
            source += R"(

struct PSOutput
{
    float4 albedo : SV_Target0;
    float4 normalRoughness : SV_Target1;
    float4 material : SV_Target2;
};

PSOutput main(VSOutput input)
{
    MaterialInput materialInput;
    materialInput.worldPosition = input.worldPosition;
    materialInput.worldNormal = normalize(input.worldNormal);
    materialInput.worldTangent = normalize(input.worldTangent.xyz);
    materialInput.tangentSign = input.worldTangent.w;
    materialInput.uv = input.uv;

    MaterialSurface surface = EvaluateMaterial(materialInput);
    surface.baseColor = saturate(surface.baseColor);
    surface.normal = normalize(surface.normal);
    surface.roughness = clamp(surface.roughness, 0.04, 1.0);
    surface.metallic = saturate(surface.metallic);
    surface.specular = saturate(surface.specular);

    PSOutput output;
    output.albedo = float4(surface.baseColor, 1.0);
    output.normalRoughness = float4(surface.normal * 0.5 + 0.5, surface.roughness);
    output.material = float4(surface.metallic, surface.specular, 0.0, 1.0);
    return output;
}
)";
            return source;
        }

        CompiledShader CompileShaderDxil(
            std::string_view source,
            const char* sourceName,
            const char* entryPoint,
            const char* target,
            std::string* outError) const
        {
            auto fail = [&](std::string message) -> CompiledShader
            {
                if (outError != nullptr)
                {
                    *outError = std::move(message);
                }
                return {};
            };

            ComPtr<IDxcUtils> utils;
            HRESULT hr = DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&utils));
            if (FAILED(hr))
            {
                return fail("Failed to create DXC utilities.");
            }

            ComPtr<IDxcCompiler3> compiler;
            hr = DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler));
            if (FAILED(hr))
            {
                return fail("Failed to create DXC compiler.");
            }

            ComPtr<IDxcIncludeHandler> includeHandler;
            hr = utils->CreateDefaultIncludeHandler(&includeHandler);
            if (FAILED(hr))
            {
                return fail("Failed to create DXC include handler.");
            }

            const std::wstring wideSourceName = Utf8ToWide(sourceName != nullptr ? std::string_view(sourceName) : std::string_view("EmbeddedShader"));
            const std::wstring wideEntryPoint = Utf8ToWide(entryPoint != nullptr ? std::string_view(entryPoint) : std::string_view("main"));
            const std::wstring wideTarget = Utf8ToWide(target != nullptr ? std::string_view(target) : std::string_view("ps_6_6"));

            std::vector<LPCWSTR> compilerOptions
            {
                L"-HV", L"2021",
                L"-Ges",
#if defined(_DEBUG)
                L"-Zi",
                L"-Qembed_debug",
                L"-Od",
#else
                L"-O3",
#endif
            };

            ComPtr<IDxcCompilerArgs> compilerArgs;
            hr = utils->BuildArguments(
                wideSourceName.c_str(),
                wideEntryPoint.c_str(),
                wideTarget.c_str(),
                compilerOptions.data(),
                static_cast<UINT32>(compilerOptions.size()),
                nullptr,
                0,
                &compilerArgs);
            if (FAILED(hr))
            {
                return fail("Failed to build DXC compiler arguments.");
            }

            DxcBuffer sourceBuffer{};
            sourceBuffer.Ptr = source.data();
            sourceBuffer.Size = source.size();
            sourceBuffer.Encoding = DXC_CP_UTF8;

            ComPtr<IDxcResult> result;
            hr = compiler->Compile(
                &sourceBuffer,
                compilerArgs->GetArguments(),
                compilerArgs->GetCount(),
                includeHandler.Get(),
                IID_PPV_ARGS(&result));
            if (FAILED(hr))
            {
                return fail("DXC shader compilation invocation failed.");
            }

            ComPtr<IDxcBlobUtf8> errors;
            (void)result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), nullptr);
            std::string diagnostics;
            if (errors != nullptr && errors->GetStringLength() > 0)
            {
                diagnostics.assign(errors->GetStringPointer(), errors->GetStringLength());
            }

            HRESULT status = S_OK;
            hr = result->GetStatus(&status);
            if (FAILED(hr) || FAILED(status))
            {
                std::string message = "DXC shader compilation failed";
                if (sourceName != nullptr && sourceName[0] != '\0')
                {
                    message += " for ";
                    message += sourceName;
                }
                message += ".";
                if (!diagnostics.empty())
                {
                    message += " ";
                    message += diagnostics;
                }
                return fail(std::move(message));
            }

            if (!diagnostics.empty())
            {
                Neo::Core::Platform::DebugPrint(diagnostics);
                if (diagnostics.back() != '\n')
                {
                    Neo::Core::Platform::DebugPrint("\n");
                }
            }

            CompiledShader compiledShader{};
            compiledShader.sourceName = sourceName != nullptr ? sourceName : "";
            hr = result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&compiledShader.bytecode), nullptr);
            if (FAILED(hr) || compiledShader.bytecode == nullptr)
            {
                return fail("DXC did not produce shader object code.");
            }

            ComPtr<IDxcBlob> reflectionBlob;
            hr = result->GetOutput(DXC_OUT_REFLECTION, IID_PPV_ARGS(&reflectionBlob), nullptr);
            if (FAILED(hr) || reflectionBlob == nullptr)
            {
                return fail("DXC did not produce shader reflection data.");
            }

            DxcBuffer reflectionData{};
            reflectionData.Ptr = reflectionBlob->GetBufferPointer();
            reflectionData.Size = reflectionBlob->GetBufferSize();
            reflectionData.Encoding = 0;
            hr = utils->CreateReflection(&reflectionData, IID_PPV_ARGS(&compiledShader.reflection));
            if (FAILED(hr) || compiledShader.reflection == nullptr)
            {
                return fail("Failed to create DXC shader reflection interface.");
            }

            hr = compiledShader.reflection->GetDesc(&compiledShader.reflectionDesc);
            if (FAILED(hr))
            {
                return fail("Failed to read DXC shader reflection description.");
            }

            if (outError != nullptr)
            {
                outError->clear();
            }
            return compiledShader;
        }

        static const char* ShaderInputTypeName(D3D_SHADER_INPUT_TYPE type)
        {
            switch (type)
            {
            case D3D_SIT_CBUFFER:
                return "CBV";
            case D3D_SIT_TEXTURE:
                return "SRV texture";
            case D3D_SIT_SAMPLER:
                return "sampler";
            case D3D_SIT_STRUCTURED:
                return "SRV structured buffer";
            case D3D_SIT_BYTEADDRESS:
                return "SRV byte address buffer";
            case D3D_SIT_UAV_RWTYPED:
            case D3D_SIT_UAV_RWSTRUCTURED:
            case D3D_SIT_UAV_RWBYTEADDRESS:
            case D3D_SIT_UAV_APPEND_STRUCTURED:
            case D3D_SIT_UAV_CONSUME_STRUCTURED:
            case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                return "UAV";
            default:
                return "resource";
            }
        }

        static bool ShaderInputToDescriptorRangeType(D3D_SHADER_INPUT_TYPE inputType, D3D12_DESCRIPTOR_RANGE_TYPE& outRangeType)
        {
            switch (inputType)
            {
            case D3D_SIT_CBUFFER:
                outRangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
                return true;
            case D3D_SIT_TEXTURE:
            case D3D_SIT_STRUCTURED:
            case D3D_SIT_BYTEADDRESS:
                outRangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
                return true;
            case D3D_SIT_SAMPLER:
                outRangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
                return true;
            case D3D_SIT_UAV_RWTYPED:
            case D3D_SIT_UAV_RWSTRUCTURED:
            case D3D_SIT_UAV_RWBYTEADDRESS:
            case D3D_SIT_UAV_APPEND_STRUCTURED:
            case D3D_SIT_UAV_CONSUME_STRUCTURED:
            case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                outRangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
                return true;
            default:
                return false;
            }
        }

        static bool IsUavShaderInput(D3D_SHADER_INPUT_TYPE inputType)
        {
            switch (inputType)
            {
            case D3D_SIT_UAV_RWTYPED:
            case D3D_SIT_UAV_RWSTRUCTURED:
            case D3D_SIT_UAV_RWBYTEADDRESS:
            case D3D_SIT_UAV_APPEND_STRUCTURED:
            case D3D_SIT_UAV_CONSUME_STRUCTURED:
            case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                return true;
            default:
                return false;
            }
        }

        static bool RootVisibilityCoversShader(D3D12_SHADER_VISIBILITY rootVisibility, D3D12_SHADER_VISIBILITY shaderVisibility)
        {
            return rootVisibility == D3D12_SHADER_VISIBILITY_ALL || rootVisibility == shaderVisibility;
        }

        static bool RegisterRangeCovers(UINT rangeStart, UINT rangeCount, UINT bindPoint, UINT bindCount)
        {
            const UINT64 requiredStart = bindPoint;
            const UINT64 requiredEnd = requiredStart + std::max(1u, bindCount);
            const UINT64 candidateStart = rangeStart;
            const UINT64 candidateEnd = rangeCount == UINT_MAX ? UINT64_MAX : candidateStart + rangeCount;
            return requiredStart >= candidateStart && requiredEnd <= candidateEnd;
        }

        static bool RootDescriptorCoversBinding(
            const D3D12_ROOT_DESCRIPTOR& descriptor,
            D3D_SHADER_INPUT_TYPE inputType,
            const D3D12_SHADER_INPUT_BIND_DESC& binding)
        {
            if (descriptor.ShaderRegister != binding.BindPoint || descriptor.RegisterSpace != binding.Space)
            {
                return false;
            }

            switch (inputType)
            {
            case D3D_SIT_CBUFFER:
            case D3D_SIT_TEXTURE:
            case D3D_SIT_STRUCTURED:
            case D3D_SIT_BYTEADDRESS:
            case D3D_SIT_UAV_RWTYPED:
            case D3D_SIT_UAV_RWSTRUCTURED:
            case D3D_SIT_UAV_RWBYTEADDRESS:
            case D3D_SIT_UAV_APPEND_STRUCTURED:
            case D3D_SIT_UAV_CONSUME_STRUCTURED:
            case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                return binding.BindCount <= 1;
            default:
                return false;
            }
        }

        static bool DescriptorTableCoversBinding(
            const D3D12_ROOT_DESCRIPTOR_TABLE& table,
            D3D_SHADER_INPUT_TYPE inputType,
            const D3D12_SHADER_INPUT_BIND_DESC& binding)
        {
            D3D12_DESCRIPTOR_RANGE_TYPE requiredRangeType{};
            if (!ShaderInputToDescriptorRangeType(inputType, requiredRangeType))
            {
                return false;
            }

            for (UINT rangeIndex = 0; rangeIndex < table.NumDescriptorRanges; ++rangeIndex)
            {
                const D3D12_DESCRIPTOR_RANGE& range = table.pDescriptorRanges[rangeIndex];
                if (range.RangeType == requiredRangeType
                    && range.RegisterSpace == binding.Space
                    && RegisterRangeCovers(range.BaseShaderRegister, range.NumDescriptors, binding.BindPoint, binding.BindCount))
                {
                    return true;
                }
            }

            return false;
        }

        static bool StaticSamplersCoverBinding(
            const D3D12_ROOT_SIGNATURE_DESC& rootSignatureDesc,
            D3D12_SHADER_VISIBILITY shaderVisibility,
            const D3D12_SHADER_INPUT_BIND_DESC& binding)
        {
            if (binding.Type != D3D_SIT_SAMPLER)
            {
                return false;
            }

            for (UINT samplerIndex = 0; samplerIndex < rootSignatureDesc.NumStaticSamplers; ++samplerIndex)
            {
                const D3D12_STATIC_SAMPLER_DESC& sampler = rootSignatureDesc.pStaticSamplers[samplerIndex];
                if (sampler.ShaderRegister == binding.BindPoint
                    && sampler.RegisterSpace == binding.Space
                    && RootVisibilityCoversShader(sampler.ShaderVisibility, shaderVisibility))
                {
                    return binding.BindCount <= 1;
                }
            }

            return false;
        }

        static bool RootParametersCoverBinding(
            const D3D12_ROOT_SIGNATURE_DESC& rootSignatureDesc,
            D3D12_SHADER_VISIBILITY shaderVisibility,
            const D3D12_SHADER_INPUT_BIND_DESC& binding)
        {
            for (UINT parameterIndex = 0; parameterIndex < rootSignatureDesc.NumParameters; ++parameterIndex)
            {
                const D3D12_ROOT_PARAMETER& parameter = rootSignatureDesc.pParameters[parameterIndex];
                if (!RootVisibilityCoversShader(parameter.ShaderVisibility, shaderVisibility))
                {
                    continue;
                }

                switch (parameter.ParameterType)
                {
                case D3D12_ROOT_PARAMETER_TYPE_CBV:
                    if (binding.Type == D3D_SIT_CBUFFER && RootDescriptorCoversBinding(parameter.Descriptor, binding.Type, binding))
                    {
                        return true;
                    }
                    break;
                case D3D12_ROOT_PARAMETER_TYPE_SRV:
                    if ((binding.Type == D3D_SIT_TEXTURE || binding.Type == D3D_SIT_STRUCTURED || binding.Type == D3D_SIT_BYTEADDRESS)
                        && RootDescriptorCoversBinding(parameter.Descriptor, binding.Type, binding))
                    {
                        return true;
                    }
                    break;
                case D3D12_ROOT_PARAMETER_TYPE_UAV:
                    if (IsUavShaderInput(binding.Type)
                        && RootDescriptorCoversBinding(parameter.Descriptor, binding.Type, binding))
                    {
                        return true;
                    }
                    break;
                case D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE:
                    if (DescriptorTableCoversBinding(parameter.DescriptorTable, binding.Type, binding))
                    {
                        return true;
                    }
                    break;
                default:
                    break;
                }
            }

            return false;
        }

        static void ValidateShaderRootSignature(
            const CompiledShader& shader,
            D3D12_SHADER_VISIBILITY shaderVisibility,
            const D3D12_ROOT_SIGNATURE_DESC& rootSignatureDesc,
            const char* rootSignatureLabel)
        {
            if (shader.reflection == nullptr)
            {
                throw std::runtime_error("Shader reflection is missing for " + shader.sourceName + ".");
            }

            for (UINT resourceIndex = 0; resourceIndex < shader.reflectionDesc.BoundResources; ++resourceIndex)
            {
                D3D12_SHADER_INPUT_BIND_DESC binding{};
                ThrowIfFailed(shader.reflection->GetResourceBindingDesc(resourceIndex, &binding),
                    "Failed to read DXC shader resource binding reflection.");

                D3D12_DESCRIPTOR_RANGE_TYPE ignoredRangeType{};
                if (!ShaderInputToDescriptorRangeType(binding.Type, ignoredRangeType))
                {
                    throw std::runtime_error(
                        "Unsupported shader resource binding in " + shader.sourceName + ": " +
                        (binding.Name != nullptr ? binding.Name : "<unnamed>") + ".");
                }

                const bool covered =
                    StaticSamplersCoverBinding(rootSignatureDesc, shaderVisibility, binding) ||
                    RootParametersCoverBinding(rootSignatureDesc, shaderVisibility, binding);
                if (!covered)
                {
                    std::string message = "DXC reflection found no matching ";
                    message += rootSignatureLabel;
                    message += " entry for ";
                    message += ShaderInputTypeName(binding.Type);
                    message += " '";
                    message += binding.Name != nullptr ? binding.Name : "<unnamed>";
                    message += "' at register ";
                    message += binding.Type == D3D_SIT_SAMPLER ? "s" :
                        binding.Type == D3D_SIT_CBUFFER ? "b" :
                        ignoredRangeType == D3D12_DESCRIPTOR_RANGE_TYPE_UAV ? "u" : "t";
                    message += std::to_string(binding.BindPoint);
                    message += ", space ";
                    message += std::to_string(binding.Space);
                    message += " in ";
                    message += shader.sourceName;
                    message += ".";
                    throw std::runtime_error(message);
                }
            }
        }

        void ValidateGeometryPixelShaderRootBindings(const CompiledShader& pixelShader) const
        {
            D3D12_DESCRIPTOR_RANGE geometryTextureRange{};
            geometryTextureRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            geometryTextureRange.NumDescriptors = kBindlessTextureDescriptorCount;
            geometryTextureRange.BaseShaderRegister = 0;
            geometryTextureRange.OffsetInDescriptorsFromTableStart = 0;

            D3D12_ROOT_PARAMETER geometryRootParameters[3]{};
            geometryRootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            geometryRootParameters[0].Descriptor.ShaderRegister = 0;
            geometryRootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            geometryRootParameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            geometryRootParameters[1].Descriptor.ShaderRegister = 1;
            geometryRootParameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            geometryRootParameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            geometryRootParameters[2].DescriptorTable.NumDescriptorRanges = 1;
            geometryRootParameters[2].DescriptorTable.pDescriptorRanges = &geometryTextureRange;
            geometryRootParameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

            D3D12_STATIC_SAMPLER_DESC geometrySampler{};
            geometrySampler.ShaderRegister = 0;
            geometrySampler.RegisterSpace = 0;
            geometrySampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

            D3D12_ROOT_SIGNATURE_DESC geometryRootSignatureDesc{};
            geometryRootSignatureDesc.NumParameters = static_cast<UINT>(std::size(geometryRootParameters));
            geometryRootSignatureDesc.pParameters = geometryRootParameters;
            geometryRootSignatureDesc.NumStaticSamplers = 1;
            geometryRootSignatureDesc.pStaticSamplers = &geometrySampler;

            ValidateShaderRootSignature(pixelShader, D3D12_SHADER_VISIBILITY_PIXEL, geometryRootSignatureDesc, "geometry pixel root signature");
        }

        ComPtr<ID3D12PipelineState> CreateGeometryPipelineState(const CompiledShader& pixelShader)
        {
            ValidateGeometryPixelShaderRootBindings(pixelShader);

            static constexpr D3D12_INPUT_ELEMENT_DESC kGeometryInputLayout[] =
            {
                { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, sizeof(float) * 3, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                { "TANGENT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, sizeof(float) * 6, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, sizeof(float) * 10, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            };

            D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
            psoDesc.pRootSignature = sceneGeometryRootSignature_.Get();
            psoDesc.VS = { sceneGeometryVertexShader_->GetBufferPointer(), sceneGeometryVertexShader_->GetBufferSize() };
            psoDesc.PS = { pixelShader.bytecode->GetBufferPointer(), pixelShader.bytecode->GetBufferSize() };
            psoDesc.BlendState = {};
            for (UINT index = 0; index < 3; ++index)
            {
                psoDesc.BlendState.RenderTarget[index].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            }
            psoDesc.SampleMask = UINT_MAX;
            psoDesc.RasterizerState = {};
            psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
            psoDesc.RasterizerState.DepthClipEnable = TRUE;
            psoDesc.DepthStencilState = {};
            psoDesc.DepthStencilState.DepthEnable = TRUE;
            psoDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            psoDesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
            psoDesc.InputLayout = { kGeometryInputLayout, static_cast<UINT>(std::size(kGeometryInputLayout)) };
            psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            psoDesc.NumRenderTargets = 3;
            psoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
            psoDesc.RTVFormats[1] = DXGI_FORMAT_R8G8B8A8_UNORM;
            psoDesc.RTVFormats[2] = DXGI_FORMAT_R8G8B8A8_UNORM;
            psoDesc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
            psoDesc.SampleDesc.Count = 1;

            ComPtr<ID3D12PipelineState> pipelineState;
            ThrowIfFailed(device_->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pipelineState)),
                "Failed to create geometry pipeline state.");
            return pipelineState;
        }

        ID3D12PipelineState* ResolveGeometryPipeline(const std::filesystem::path& contentRoot, const std::string& shaderPath)
        {
            const std::filesystem::path resolvedShaderPath = ResolveProjectAssetPath(contentRoot, shaderPath);
            if (resolvedShaderPath.empty())
            {
                return defaultGeometryPso_.Get();
            }

            ShaderCacheEntry& entry = shaderCache_[NormalizeAssetKey(resolvedShaderPath)];
            if (!entry.dirty)
            {
                return entry.pipelineState != nullptr ? entry.pipelineState.Get() : defaultGeometryPso_.Get();
            }

            std::error_code ec;
            const std::filesystem::file_time_type lastWriteTime = std::filesystem::last_write_time(resolvedShaderPath, ec);
            if (ec)
            {
                entry.dirty = false;
                entry.error = "Failed to stat shader: " + resolvedShaderPath.generic_string();
                return entry.pipelineState != nullptr ? entry.pipelineState.Get() : defaultGeometryPso_.Get();
            }

            if (entry.compiled && entry.hasTimestamp && entry.lastWriteTime == lastWriteTime && entry.pipelineState != nullptr)
            {
                entry.lastValidatedFrame = textureStreamingTickMs_;
                entry.dirty = false;
                return entry.pipelineState.Get();
            }

            std::ifstream file(resolvedShaderPath, std::ios::binary);
            if (!file)
            {
                entry.dirty = false;
                entry.error = "Failed to open shader: " + resolvedShaderPath.generic_string();
                return entry.pipelineState != nullptr ? entry.pipelineState.Get() : defaultGeometryPso_.Get();
            }

            std::string userShaderSource((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            const std::string fullShaderSource = BuildMaterialPixelShaderSource(userShaderSource);

            std::string errorMessage;
            const CompiledShader pixelShader = CompileShaderDxil(fullShaderSource, resolvedShaderPath.string().c_str(), "main", "ps_6_6", &errorMessage);
            if (pixelShader.bytecode == nullptr)
            {
                entry.absolutePath = resolvedShaderPath;
                entry.lastWriteTime = lastWriteTime;
                entry.hasTimestamp = true;
                entry.lastValidatedFrame = textureStreamingTickMs_;
                entry.dirty = false;
                entry.error = errorMessage;
                return entry.pipelineState != nullptr ? entry.pipelineState.Get() : defaultGeometryPso_.Get();
            }

            entry.absolutePath = resolvedShaderPath;
            entry.lastWriteTime = lastWriteTime;
            entry.hasTimestamp = true;
            entry.compiled = true;
            entry.lastValidatedFrame = textureStreamingTickMs_;
            entry.dirty = false;
            entry.error.clear();
            entry.pipelineState = CreateGeometryPipelineState(pixelShader);
            RegisterSceneDependencyChange();
            return entry.pipelineState.Get();
        }

        void EnsureSceneAssets(const std::vector<SceneNodeState>& sceneNodes, const std::filesystem::path& contentRoot)
        {
            const bool validateTextures = textureAssetValidationDirty_;
            for (const SceneNodeState& node : sceneNodes)
            {
                if (!IsMaterialMeshNodeKind(node.kind))
                {
                    continue;
                }

                ResolveGeometryPipeline(contentRoot, node.material.shaderPath);

                if (!validateTextures || node.kind != SceneNodeKind::StaticMesh)
                {
                    continue;
                }

                const std::filesystem::path meshPath = ResolveRuntimeMeshPath(contentRoot, node.assetPath);
                if (!EnsureMeshLoaded(meshPath))
                {
                    continue;
                }

                MeshCacheEntry* meshEntry = FindMeshCacheEntry(meshPath);
                if (meshEntry == nullptr || !meshEntry->loaded)
                {
                    continue;
                }

                for (const CachedMeshMaterial& material : meshEntry->materials)
                {
                    ResolveMaterialTexture(contentRoot, meshPath, &material, TextureSemantic::BaseColor, true);
                    ResolveMaterialTexture(contentRoot, meshPath, &material, TextureSemantic::Normal, false);
                    ResolveMaterialTexture(contentRoot, meshPath, &material, TextureSemantic::Metallic, false);
                    ResolveMaterialTexture(contentRoot, meshPath, &material, TextureSemantic::Roughness, false);
                    ResolveMaterialTexture(contentRoot, meshPath, &material, TextureSemantic::Specular, false);
                }
            }
            if (validateTextures)
            {
                textureAssetValidationDirty_ = false;
            }
        }

        void ResizeSceneVertexBuffer(
            ComPtr<ID3D12Resource>& resource,
            SceneVertex*& mappedVertices,
            UINT& capacity,
            UINT requiredCapacity)
        {
            if (requiredCapacity <= capacity && resource != nullptr && mappedVertices != nullptr)
            {
                return;
            }

            const UINT newCapacity = std::max(requiredCapacity, capacity == 0 ? kSceneVertexCapacity : capacity * 2);

            if (resource != nullptr)
            {
                resource.Reset();
                mappedVertices = nullptr;
            }

            D3D12_HEAP_PROPERTIES heapProps{};
            heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;

            D3D12_RESOURCE_DESC resourceDesc{};
            resourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            resourceDesc.Width = static_cast<UINT64>(newCapacity) * static_cast<UINT64>(sizeof(SceneVertex));
            resourceDesc.Height = 1;
            resourceDesc.DepthOrArraySize = 1;
            resourceDesc.MipLevels = 1;
            resourceDesc.SampleDesc.Count = 1;
            resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &resourceDesc,
                    D3D12_RESOURCE_STATE_GENERIC_READ,
                    nullptr,
                    IID_PPV_ARGS(&resource)),
                "Failed to create scene upload buffer.");

            void* mapped = nullptr;
            ThrowIfFailed(resource->Map(0, nullptr, &mapped), "Failed to map scene upload buffer.");
            mappedVertices = static_cast<SceneVertex*>(mapped);
            capacity = newCapacity;
        }

        void UpdateCachedGeometryNodeState(const std::vector<SceneNodeState>& sceneNodes)
        {
            cachedGeometryNodeStates_.resize(sceneNodes.size());
            for (std::size_t index = 0; index < sceneNodes.size(); ++index)
            {
                const SceneNodeState& node = sceneNodes[index];
                CachedGeometryNodeState& cachedNode = cachedGeometryNodeStates_[index];
                cachedNode.kind = node.kind;
                cachedNode.transform = node.transform;
                cachedNode.assetPath = node.assetPath;
                cachedNode.shaderPath = node.material.shaderPath;
                cachedNode.baseColorTexture = node.material.baseColorTexture;
                cachedNode.normalTexture = node.material.normalTexture;
                cachedNode.metallicTexture = node.material.metallicTexture;
                cachedNode.roughnessTexture = node.material.roughnessTexture;
                cachedNode.specularTexture = node.material.specularTexture;
            }
        }

        void UpdateCachedGeometryNodeTransforms(const std::vector<SceneNodeState>& sceneNodes)
        {
            if (cachedGeometryNodeStates_.size() != sceneNodes.size())
            {
                return;
            }

            for (std::size_t index = 0; index < sceneNodes.size(); ++index)
            {
                cachedGeometryNodeStates_[index].transform = sceneNodes[index].transform;
            }
        }

        static void AllocateImGuiDescriptor(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* outCpuHandle, D3D12_GPU_DESCRIPTOR_HANDLE* outGpuHandle)
        {
            auto* allocator = static_cast<DescriptorAllocator*>(info->UserData);
            allocator->Allocate(outCpuHandle, outGpuHandle);
        }

        static void FreeImGuiDescriptor(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle, D3D12_GPU_DESCRIPTOR_HANDLE)
        {
            auto* allocator = static_cast<DescriptorAllocator*>(info->UserData);
            allocator->Free(cpuHandle);
        }

        void ApplyImGuiTheme()
        {
            ImGuiStyle& style = ImGui::GetStyle();
            style.WindowRounding = 6.0f;
            style.ChildRounding = 6.0f;
            style.FrameRounding = 5.0f;
            style.PopupRounding = 6.0f;
            style.ScrollbarRounding = 8.0f;
            style.GrabRounding = 5.0f;
            style.WindowBorderSize = 0.0f;
            style.FrameBorderSize = 0.0f;
            style.WindowPadding = ImVec2(12.0f, 12.0f);
            style.FramePadding = ImVec2(10.0f, 6.0f);
            style.ItemSpacing = ImVec2(8.0f, 6.0f);
            style.IndentSpacing = 18.0f;
            style.ScrollbarSize = 16.0f;

            const ImVec4 bg = ImVec4(0.07f, 0.09f, 0.11f, 1.0f);
            const ImVec4 panel = ImVec4(0.11f, 0.13f, 0.16f, 1.0f);
            const ImVec4 panelHover = ImVec4(0.16f, 0.20f, 0.25f, 1.0f);
            const ImVec4 accent = ImVec4(0.32f, 0.72f, 0.92f, 1.0f);
            const ImVec4 accentHot = ImVec4(0.40f, 0.82f, 1.00f, 1.0f);
            const ImVec4 textMuted = ImVec4(0.67f, 0.72f, 0.77f, 1.0f);

            style.Colors[ImGuiCol_Text] = ImVec4(0.92f, 0.94f, 0.96f, 1.0f);
            style.Colors[ImGuiCol_TextDisabled] = textMuted;
            style.Colors[ImGuiCol_WindowBg] = bg;
            style.Colors[ImGuiCol_ChildBg] = panel;
            style.Colors[ImGuiCol_PopupBg] = ImVec4(0.09f, 0.11f, 0.13f, 0.98f);
            style.Colors[ImGuiCol_Border] = ImVec4(0.20f, 0.24f, 0.29f, 0.65f);
            style.Colors[ImGuiCol_FrameBg] = panel;
            style.Colors[ImGuiCol_FrameBgHovered] = panelHover;
            style.Colors[ImGuiCol_FrameBgActive] = accent;
            style.Colors[ImGuiCol_TitleBg] = ImVec4(0.08f, 0.10f, 0.12f, 1.0f);
            style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.10f, 0.13f, 0.16f, 1.0f);
            style.Colors[ImGuiCol_TitleBgCollapsed] = ImVec4(0.08f, 0.10f, 0.12f, 0.90f);
            style.Colors[ImGuiCol_Header] = ImVec4(0.16f, 0.20f, 0.25f, 1.0f);
            style.Colors[ImGuiCol_HeaderHovered] = panelHover;
            style.Colors[ImGuiCol_HeaderActive] = accent;
            style.Colors[ImGuiCol_Button] = ImVec4(0.16f, 0.19f, 0.23f, 1.0f);
            style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.22f, 0.29f, 0.36f, 1.0f);
            style.Colors[ImGuiCol_ButtonActive] = accent;
            style.Colors[ImGuiCol_Tab] = ImVec4(0.10f, 0.12f, 0.15f, 1.0f);
            style.Colors[ImGuiCol_TabHovered] = accentHot;
            style.Colors[ImGuiCol_TabActive] = accent;
            style.Colors[ImGuiCol_TabUnfocused] = ImVec4(0.08f, 0.10f, 0.12f, 1.0f);
            style.Colors[ImGuiCol_TabUnfocusedActive] = ImVec4(0.12f, 0.15f, 0.18f, 1.0f);
            style.Colors[ImGuiCol_Separator] = ImVec4(0.20f, 0.24f, 0.29f, 1.0f);
            style.Colors[ImGuiCol_SeparatorHovered] = accentHot;
            style.Colors[ImGuiCol_SeparatorActive] = accent;
            style.Colors[ImGuiCol_CheckMark] = accentHot;
            style.Colors[ImGuiCol_SliderGrab] = accent;
            style.Colors[ImGuiCol_SliderGrabActive] = accentHot;
            style.Colors[ImGuiCol_DockingPreview] = accent;
            style.Colors[ImGuiCol_NavHighlight] = accent;
        }

        D3D12_CPU_DESCRIPTOR_HANDLE GetCurrentRtvHandle() const
        {
            D3D12_CPU_DESCRIPTOR_HANDLE handle = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
            handle.ptr += static_cast<SIZE_T>(frameIndex_) * static_cast<SIZE_T>(rtvDescriptorSize_);
            return handle;
        }

        void BindCurrentBackBuffer()
        {
            const D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = GetCurrentRtvHandle();
            commandList_->OMSetRenderTargets(1, &rtvHandle, FALSE, nullptr);
        }

        void WaitForCurrentFrame()
        {
            const UINT64 fenceValue = fenceValues_[frameIndex_];
            if (fenceValue == 0 || fence_->GetCompletedValue() >= fenceValue)
            {
                return;
            }

            ThrowIfFailed(fence_->SetEventOnCompletion(fenceValue, fenceEvent_),
                "Failed to set fence completion event.");
            WaitForSingleObject(fenceEvent_, INFINITE);
        }

        void WaitForGpu()
        {
            const UINT64 fenceValue = nextFenceValue_++;
            ThrowIfFailed(commandQueue_->Signal(fence_.Get(), fenceValue), "Failed to signal GPU fence.");
            ThrowIfFailed(fence_->SetEventOnCompletion(fenceValue, fenceEvent_), "Failed to set GPU fence event.");
            WaitForSingleObject(fenceEvent_, INFINITE);
        }

        struct CachedLineSceneNodeState
        {
            SceneNodeKind kind = SceneNodeKind::EditorCamera;
            TransformState transform{};
            std::string assetPath{};
            float lightRange = 0.0f;
        };

        struct CachedGeometryNodeState
        {
            SceneNodeKind kind = SceneNodeKind::EditorCamera;
            TransformState transform{};
            std::string assetPath{};
            std::string shaderPath{};
            std::string baseColorTexture{};
            std::string normalTexture{};
            std::string metallicTexture{};
            std::string roughnessTexture{};
            std::string specularTexture{};
        };

        HWND hwnd_ = nullptr;
        UINT width_ = 0;
        UINT height_ = 0;
        bool initialized_ = false;

        ComPtr<IDXGIFactory6> factory_;
        ComPtr<ID3D12Device> device_;
        ComPtr<ID3D12CommandQueue> commandQueue_;
        ComPtr<IDXGISwapChain3> swapChain_;
        ComPtr<ID3D12DescriptorHeap> rtvHeap_;
        ComPtr<ID3D12DescriptorHeap> srvHeap_;
        std::array<ComPtr<ID3D12Resource>, kFrameCount> renderTargets_{};
        std::array<ComPtr<ID3D12CommandAllocator>, kFrameCount> commandAllocators_{};
        ComPtr<ID3D12GraphicsCommandList> commandList_;
        ComPtr<ID3D12Fence> fence_;
        HANDLE fenceEvent_ = nullptr;
        UINT rtvDescriptorSize_ = 0;
        UINT frameIndex_ = 0;
        UINT64 nextFenceValue_ = 1;
        std::array<UINT64, kFrameCount> fenceValues_{};
        std::array<float, 4> clearColor_{ 0.03f, 0.07f, 0.12f, 1.0f };
        std::array<float, 4> kClearNormal_{ 0.5f, 0.5f, 1.0f, 1.0f };
        std::array<float, 4> kClearMaterial_{ 0.0f, 0.5f, 0.0f, 1.0f };
        DescriptorAllocator descriptorAllocator_{};
        DescriptorAllocator sceneDescriptorAllocator_{};
        UINT sceneSrvDescriptorSize_ = 0;
        bool imguiContextCreated_ = false;
        bool imguiWin32Initialized_ = false;
        bool imguiDx12Initialized_ = false;
        bool allowTearing_ = false;
        ComPtr<ID3D12RootSignature> sceneGeometryRootSignature_;
        ComPtr<ID3D12RootSignature> sceneLightingRootSignature_;
        ComPtr<ID3D12RootSignature> sceneLineRootSignature_;
        ComPtr<ID3D12PipelineState> defaultGeometryPso_;
        ComPtr<ID3D12PipelineState> sceneLightingPso_;
        ComPtr<ID3D12PipelineState> sceneLinePso_;
        ComPtr<ID3D12PipelineState> sceneOverlayLinePso_;
        ComPtr<IDxcBlob> sceneGeometryVertexShader_;
        ComPtr<ID3D12DescriptorHeap> sceneSrvHeap_;
        ComPtr<ID3D12DescriptorHeap> sceneRtvHeap_;
        ComPtr<ID3D12DescriptorHeap> sceneDsvHeap_;
        ComPtr<ID3D12Resource> sceneColorTexture_;
        ComPtr<ID3D12Resource> sceneDepthTexture_;
        ComPtr<ID3D12Resource> sceneGBufferAlbedoTexture_;
        ComPtr<ID3D12Resource> sceneGBufferNormalTexture_;
        ComPtr<ID3D12Resource> sceneGBufferMaterialTexture_;
        ComPtr<ID3D12Resource> sceneFrameConstantBuffer_;
        ComPtr<ID3D12Resource> sceneObjectConstantBuffer_;
        ComPtr<ID3D12Resource> sceneLightingConstantBuffer_;
        ComPtr<ID3D12Resource> defaultWhiteTexture_;
        ComPtr<ID3D12Resource> defaultBlackTexture_;
        ComPtr<ID3D12Resource> defaultNormalTexture_;
        ComPtr<ID3D12Resource> sceneLineVertexBuffer_;
        ComPtr<ID3D12Resource> sceneOverlayLineVertexBuffer_;
        std::uint8_t* sceneFrameConstantBufferMapped_ = nullptr;
        std::uint8_t* sceneObjectConstantBufferMapped_ = nullptr;
        std::uint8_t* sceneLightingConstantBufferMapped_ = nullptr;
        SceneVertex* sceneLineMapped_ = nullptr;
        SceneVertex* sceneOverlayLineMapped_ = nullptr;
        UINT sceneRtvDescriptorSize_ = 0;
        UINT sceneFrameConstantBufferCapacity_ = 0;
        UINT sceneObjectConstantBufferCapacity_ = 0;
        UINT sceneLightingConstantBufferCapacity_ = 0;
        UINT sceneLineVertexCapacity_ = 0;
        UINT sceneOverlayLineVertexCapacity_ = 0;
        D3D12_VERTEX_BUFFER_VIEW sceneLineVbv_{};
        D3D12_VERTEX_BUFFER_VIEW sceneOverlayLineVbv_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneColorRtv_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneGBufferAlbedoRtv_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneGBufferNormalRtv_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneGBufferMaterialRtv_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneDsvHandle_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneSrvCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneGBufferAlbedoSrvCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneGBufferNormalSrvCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneGBufferMaterialSrvCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneDepthSrvCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE defaultWhiteTextureSrvCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE defaultBlackTextureSrvCpu_{};
        D3D12_CPU_DESCRIPTOR_HANDLE defaultNormalTextureSrvCpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneSrvGpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneGBufferAlbedoSrvGpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneGBufferNormalSrvGpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneGBufferMaterialSrvGpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneDepthSrvGpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE defaultWhiteTextureSrv_{};
        D3D12_GPU_DESCRIPTOR_HANDLE defaultBlackTextureSrv_{};
        D3D12_GPU_DESCRIPTOR_HANDLE defaultNormalTextureSrv_{};
        bool sceneSrvAllocated_ = false;
        ImTextureID sceneTextureId_ = 0;
        UINT sceneWidth_ = 0;
        UINT sceneHeight_ = 0;
        std::vector<SceneVertex> sceneLineScratch_{};
        std::vector<SceneVertex> sceneOverlayLineScratch_{};
        std::vector<SceneVertex> cachedGridLineScratch_{};
        std::vector<SceneVertex> cachedSceneLineScratch_{};
        std::vector<SceneVertex> cachedSceneOverlayLineScratch_{};
        GpuSubmesh cubeMesh_{};
        Bounds3f cubeMeshBounds_{};
        std::array<std::vector<ComPtr<ID3D12Resource>>, kFrameCount> frameUploadGarbage_{};
        std::array<TextureUploadRing, kFrameCount> textureArrayUploadRings_{};
        std::unordered_map<std::string, MeshCacheEntry> meshCache_{};
        std::unordered_map<std::string, TextureCacheEntry> textureCache_{};
        std::vector<TextureArrayBatch> textureArrayBatches_{};
        std::unordered_map<std::string, std::vector<std::size_t>> textureArrayBatchLookup_{};
        std::unordered_map<std::string, ShaderTextureOverrideCacheEntry> shaderTextureOverrideCache_{};
        std::unordered_map<std::string, ShaderCacheEntry> shaderCache_{};
        std::uint64_t textureStreamingFrame_ = 0;
        std::uint64_t textureStreamingTickMs_ = 0;
        std::uint64_t nextSceneAssetRefreshTickMs_ = 0;
        std::uint64_t nextTextureBudgetEnforcementTickMs_ = 0;
        std::uint64_t textureStreamingResidentBytes_ = 0;
        std::uint64_t textureStreamingBudgetBytes_ = 96ull * 1024ull * 1024ull;
        bool textureAssetValidationDirty_ = true;
        ComPtr<IWICImagingFactory> wicFactory_;
        bool rendererComInitialized_ = false;
        std::uint64_t sceneDependencyEpoch_ = 1;
        std::uint64_t cachedSceneDependencyEpoch_ = 0;
        Mat4f cachedInverseViewProj_{};
        std::array<float, 3> cachedInverseViewProjCameraPosition_{};
        float cachedInverseViewProjYaw_ = 0.0f;
        float cachedInverseViewProjPitch_ = 0.0f;
        UINT cachedInverseViewProjWidth_ = 0;
        UINT cachedInverseViewProjHeight_ = 0;
        bool cachedInverseViewProjValid_ = false;

        // Cached geometry draw items are rebuilt only when scene node assets
        // or material bindings change, not when transforms or the camera move.
        // This prevents
        // ResolveGeometryPipeline / ResolveNodeTexture (which allocate strings,
        // probe hash maps, and periodically issue filesystem syscalls) from
        // running on every frame during camera movement.
        std::vector<GeometryDrawItem> cachedGeometryDrawItems_{};
        std::uint64_t cachedGeometryDrawItemsEpoch_ = std::numeric_limits<std::uint64_t>::max();
        bool cachedGeometryDrawItemsValid_ = false;
        std::vector<CachedGeometryNodeState> cachedGeometryNodeStates_{};
        std::vector<CachedLineSceneNodeState> cachedLineScratchNodes_{};
        std::vector<bool> cachedLineScratchSelection_{};
        std::uint64_t cachedLineScratchEpoch_ = std::numeric_limits<std::uint64_t>::max();
        ViewportMode cachedLineScratchViewportMode_ = ViewportMode::Edit;
    };

    class EngineAppImpl
    {
    public:
        ~EngineAppImpl()
        {
            Shutdown();
        }

        int Run(HINSTANCE instance, int showCommand)
        {
            try
            {
                Neo::Core::Platform::EnableHighDpiAwareness();

                if (!CreateAppWindow(instance))
                {
                    return -1;
                }

                Neo::Core::Platform::DebugPrint("Neo Engine startup\n");
                renderer_.Initialize(hwnd_, clientWidth_, clientHeight_);
                physics_.Initialize();
                InitializeLauncherState();

                ShowWindow(hwnd_, showCommand);
                UpdateWindow(hwnd_);

                MSG msg{};

                while (msg.message != WM_QUIT)
                {
                    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE))
                    {
                        TranslateMessage(&msg);
                        DispatchMessage(&msg);
                    }

                    if (msg.message == WM_QUIT)
                    {
                        break;
                    }

                    if (!renderer_.CanRender())
                    {
                        WaitMessage();
                        continue;
                    }

                    frameArena_.BeginFrame();
                    const Neo::Core::FrameInfo frameInfo = framePipeline_.BeginFrame();
                    const float deltaSeconds = static_cast<float>(frameInfo.deltaSeconds);

                    framePipeline_.RunStage("Physics", [this, deltaSeconds]()
                        {
                            if (viewportMode_ == ViewportMode::Play && !simulationPaused_)
                            {
                                physics_.Step(deltaSeconds);
                            }
                        });

                    framePipeline_.RunStage("Editor", [this, deltaSeconds]()
                        {
                            renderer_.BeginFrame();
                            BuildUi(deltaSeconds);
                            renderer_.EndFrame();
                        });

                    framePipeline_.EndFrame();
                }

                const int exitCode = static_cast<int>(msg.wParam);
                Shutdown();
                return exitCode;
            }
            catch (const std::exception& ex)
            {
                Shutdown();
                MessageBoxA(nullptr, ex.what(), "Neo Engine Error", MB_OK | MB_ICONERROR);
                return -1;
            }
        }

    private:
        bool CreateAppWindow(HINSTANCE instance)
        {
            constexpr wchar_t kClassName[] = L"NeoEngineWindowClass";

            WNDCLASSEXW windowClass{};
            windowClass.cbSize = sizeof(windowClass);
            windowClass.style = CS_HREDRAW | CS_VREDRAW;
            windowClass.lpfnWndProc = &EngineAppImpl::WndProc;
            windowClass.hInstance = instance;
            windowClass.hCursor = LoadCursor(nullptr, IDC_ARROW);
            windowClass.lpszClassName = kClassName;

            if (!RegisterClassExW(&windowClass))
            {
                const DWORD lastError = GetLastError();
                if (lastError != ERROR_CLASS_ALREADY_EXISTS)
                {
                    return false;
                }
            }

            RECT rect{ 0, 0, static_cast<LONG>(clientWidth_), static_cast<LONG>(clientHeight_) };
            AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);

            hwnd_ = CreateWindowExW(
                0,
                kClassName,
                L"Neo Engine",
                WS_OVERLAPPEDWINDOW,
                CW_USEDEFAULT,
                CW_USEDEFAULT,
                rect.right - rect.left,
                rect.bottom - rect.top,
                nullptr,
                nullptr,
                instance,
                this);

            return hwnd_ != nullptr;
        }

        void Shutdown()
        {
            if (shutDown_)
            {
                return;
            }

            if (currentProject_.IsValid())
            {
                SaveAll();
            }

            engineJobSystem_.Shutdown();
            renderer_.Shutdown();
            physics_.Shutdown();
            shutDown_ = true;
        }

        void InitializeLauncherState()
        {
            mode_ = AppMode::Launcher;
            showDemoWindow_ = false;
            contentDrawerOpen_ = false;
            contentDrawerAnimation_ = 0.0f;
            contentCategory_ = ContentCategory::All;
            projectDirty_ = false;
            saveStatusTimer_ = 0.0f;
            saveStatusMessage_.clear();
            launcherSection_ = LauncherSection::Projects;
            currentProject_ = Neo::Core::Project{};

            const std::string currentLocation = std::filesystem::current_path().generic_string();
            recentProjectsFile_ = std::filesystem::current_path() / "NeoEngine.recent";
            std::snprintf(launcherProjectName_.data(), launcherProjectName_.size(), "%s", "NewProject");
            launcherProjectLocation_[0] = '\0';
            std::snprintf(openProjectPath_.data(), openProjectPath_.size(), "%s", currentLocation.c_str());

            LoadRecentProjects();
            UpdateWindowTitle();
        }

        void UpdateWindowTitle()
        {
            std::wstring title;
            if (mode_ == AppMode::Launcher)
            {
                title = L"Neo Engine Launcher";
            }
            else
            {
                title = L"Neo Engine";
                if (currentProject_.IsValid())
                {
                    const std::string projectName = currentProject_.Info().name + (projectDirty_ ? " *" : "");
                    title += L" - ";
                    title += std::wstring(projectName.begin(), projectName.end());
                }
            }

            SetWindowTextW(hwnd_, title.c_str());
        }

        void LoadRecentProjects()
        {
            recentProjects_.clear();
            std::ifstream file(recentProjectsFile_);
            if (!file)
            {
                return;
            }

            std::string line;
            while (std::getline(file, line))
            {
                if (!line.empty())
                {
                    recentProjects_.emplace_back(line);
                }
            }

            if (!recentProjects_.empty())
            {
                const std::string mostRecent = recentProjects_.front().generic_string();
                std::snprintf(openProjectPath_.data(), openProjectPath_.size(), "%s", mostRecent.c_str());
            }
        }

        void SaveRecentProjects() const
        {
            std::ofstream file(recentProjectsFile_, std::ios::trunc);
            if (!file)
            {
                return;
            }

            for (const std::filesystem::path& projectPath : recentProjects_)
            {
                file << projectPath.generic_string() << '\n';
            }
        }

        void AddRecentProject(const std::filesystem::path& projectPath)
        {
            recentProjects_.erase(std::remove(recentProjects_.begin(), recentProjects_.end(), projectPath), recentProjects_.end());
            recentProjects_.insert(recentProjects_.begin(), projectPath);
            if (recentProjects_.size() > 8)
            {
                recentProjects_.resize(8);
            }
            SaveRecentProjects();
        }

        bool CreateProjectFromLauncher()
        {
            std::string errorMessage;
            const std::string locationText = launcherProjectLocation_.data();
            if (locationText.empty())
            {
                MessageBoxA(hwnd_, "Choose a project folder before creating a project.", "Create Project Failed", MB_OK | MB_ICONWARNING);
                return false;
            }

            std::error_code ec;
            std::filesystem::path projectRoot = std::filesystem::absolute(std::filesystem::path(locationText), ec);
            if (ec)
            {
                ec.clear();
                projectRoot = std::filesystem::path(locationText);
            }

            const std::string projectName = launcherProjectName_.data();
            if (!currentProject_.Create(projectRoot, projectName, &errorMessage))
            {
                MessageBoxA(hwnd_, errorMessage.c_str(), "Create Project Failed", MB_OK | MB_ICONERROR);
                return false;
            }

            AddRecentProject(currentProject_.RootPath());
            BeginProjectLoading();
            const std::string createdProjectRoot = currentProject_.RootPath().generic_string();
            std::snprintf(openProjectPath_.data(), openProjectPath_.size(), "%s", createdProjectRoot.c_str());
            return true;
        }

        bool OpenProjectFromLauncher(const std::filesystem::path& projectPath)
        {
            std::string errorMessage;
            if (!currentProject_.Open(projectPath, &errorMessage))
            {
                MessageBoxA(hwnd_, errorMessage.c_str(), "Open Project Failed", MB_OK | MB_ICONERROR);
                return false;
            }

            AddRecentProject(currentProject_.RootPath());
            BeginProjectLoading();
            const std::string projectRoot = currentProject_.RootPath().generic_string();
            std::snprintf(openProjectPath_.data(), openProjectPath_.size(), "%s", projectRoot.c_str());
            return true;
        }

        void ResetSceneGraphToDefaults()
        {
            sceneNodes_ =
            {
                SceneNodeState{ SceneNodeKind::EditorCamera, "Editor Camera", TransformState{ { 0.0f, 2.5f, -8.0f }, { -2.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } } },
                SceneNodeState{ SceneNodeKind::DynamicBox, "Cube", TransformState{ { 0.0f, 3.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } } }
            };
            for (SceneNodeState& node : sceneNodes_)
            {
                if (IsMaterialMeshNodeKind(node.kind))
                {
                    node.material = DefaultMaterialState();
                }
            }
            sceneNodes_[1].mobility = NodeMobility::Movable;
            sceneNodes_[1].physics.simulate = true;
            selectedSceneNodes_.assign(sceneNodes_.size(), false);
            selectedSceneNode_ = -1;
            selectionPivotSceneNode_ = -1;
            playSessionTransformBackup_.clear();
        }

        void EnsureSelectionStorageMatchesSceneNodes()
        {
            SanitizeSceneSelection();
        }

        void ActivateProject()
        {
            mode_ = AppMode::Editor;
            projectDirty_ = false;
            saveStatusTimer_ = 0.0f;
            saveStatusMessage_ = "Loaded project";
            contentDrawerOpen_ = false;
            contentSearch_[0] = '\0';
            contentFolder_.clear();
            selectedContentItem_ = 0;
            contentCategory_ = ContentCategory::All;
            staticMeshEditorOpen_ = false;
            staticMeshEditorAssetPath_.clear();
            staticMeshEditorUndoStack_.clear();
            staticMeshEditorEditTransactionActive_ = false;
            staticMeshEditorGizmoActive_ = false;
            meshCollisionSettings_.clear();
            SyncCameraNodeFromCameraState();
            physics_.ClearSceneBodies();
            QueueExistingProjectTexturesForCompression();
            QueueExistingProjectMeshesForConversion();

            UpdateWindowTitle();
        }

        void BeginProjectLoading()
        {
            projectLoadActive_ = true;
            projectLoadStage_ = 0;
            projectLoadStageTime_ = 0.0f;
            projectLoadElapsed_ = 0.0f;
            projectLoadProgress_ = 0.0f;
            projectLoadMessage_ = "Starting project load";
            projectLoadShaderCompileCount_ = 0;
            mode_ = AppMode::Loading;
            viewportMode_ = ViewportMode::Edit;
            gizmoMode_ = GizmoMode::Translate;
            simulationPaused_ = false;
            viewportCameraActive_ = false;
            camera_ = CameraState{};
            ResetSceneGraphToDefaults();
            UpdateWindowTitle();
        }

        void UpdateProjectLoading(float deltaSeconds)
        {
            if (!projectLoadActive_)
            {
                return;
            }

            constexpr std::array<float, 5> kStageDurations{ 0.18f, 0.22f, 0.20f, 0.22f, 0.18f };
            constexpr std::array<const char*, 5> kStageLabels
            {
                "Loading content database",
                "Refreshing asset index",
                "Loading editor state",
                "Compiling shaders",
                "Preparing viewport and UI"
            };

            projectLoadElapsed_ += deltaSeconds;
            projectLoadStageTime_ += deltaSeconds;

            while (projectLoadStage_ < kStageDurations.size() && projectLoadStageTime_ >= kStageDurations[projectLoadStage_])
            {
                projectLoadStageTime_ -= kStageDurations[projectLoadStage_];

                switch (projectLoadStage_)
                {
                case 0:
                    assetDatabase_.SetRoot(currentProject_.ContentPath());
                    EnsureDefaultShaderAsset();
                    projectLoadMessage_ = "Loading content database";
                    break;
                case 1:
                    assetDatabase_.Refresh();
                    projectLoadMessage_ = "Refreshing asset index";
                    break;
                case 2:
                    LoadEditorState();
                    projectLoadMessage_ = "Loading editor state";
                    break;
                case 3:
                    projectLoadShaderCompileCount_ = renderer_.PrecompileMaterialShaders(currentProject_.ContentPath(), sceneNodes_);
                    projectLoadMessage_ = projectLoadShaderCompileCount_ > 0 ? "Compiling shaders" : "Shader cache ready";
                    break;
                case 4:
                    dockLayoutInitialized_ = false;
                    projectLoadMessage_ = "Preparing viewport and UI";
                    break;
                default:
                    break;
                }

                ++projectLoadStage_;
                projectLoadProgress_ = std::min(1.0f, static_cast<float>(projectLoadStage_) / static_cast<float>(kStageDurations.size()));
            }

            if (projectLoadStage_ < kStageDurations.size())
            {
                const float stageProgress = std::clamp(projectLoadStageTime_ / kStageDurations[projectLoadStage_], 0.0f, 1.0f);
                projectLoadProgress_ = (static_cast<float>(projectLoadStage_) + stageProgress) / static_cast<float>(kStageDurations.size());
                projectLoadMessage_ = kStageLabels[projectLoadStage_];
            }
            else if (projectLoadElapsed_ >= 0.80f)
            {
                projectLoadProgress_ = 1.0f;
                projectLoadMessage_ = "Finalizing editor";
                projectLoadActive_ = false;
                ActivateProject();
            }
            else
            {
                projectLoadProgress_ = 1.0f;
                projectLoadMessage_ = "Finalizing editor";
            }
        }

        void ReturnToLauncher()
        {
            SaveAll();
            mode_ = AppMode::Launcher;
            launcherSection_ = LauncherSection::Projects;
            UpdateWindowTitle();
        }

        void SaveAll()
        {
            if (!currentProject_.IsValid())
            {
                return;
            }

            const bool editorSaved = SaveEditorState();
            std::string errorMessage;
            const bool manifestSaved = currentProject_.SaveManifest(&errorMessage);
            if (editorSaved && manifestSaved)
            {
                projectDirty_ = false;
                saveStatusMessage_ = "Saved";
                saveStatusTimer_ = 2.0f;
                UpdateWindowTitle();
            }
            else
            {
                projectDirty_ = true;
                saveStatusMessage_ = errorMessage.empty() ? "Save failed" : errorMessage;
                saveStatusTimer_ = 3.0f;
                Neo::Core::Platform::DebugPrint(saveStatusMessage_);
                Neo::Core::Platform::DebugPrint("\n");
                UpdateWindowTitle();
            }
        }

        bool SaveEditorState()
        {
            if (!currentProject_.IsValid())
            {
                return false;
            }

            std::error_code ec;
            std::filesystem::create_directories(currentProject_.SavedPath(), ec);

            std::ofstream file(currentProject_.EditorStatePath(), std::ios::trunc);
            if (!file)
            {
                return false;
            }

            file << "selected=" << PrimarySelectedSceneNodeIndex() << '\n';
            file << "selectedContent=" << selectedContentItem_ << '\n';
            file << "contentDrawer=" << (contentDrawerOpen_ ? 1 : 0) << '\n';
            file << "contentSearch=" << contentSearch_.data() << '\n';
            file << "contentFolder=" << contentFolder_ << '\n';
            file << "cameraPos=" << camera_.position[0] << ',' << camera_.position[1] << ',' << camera_.position[2] << '\n';
            file << "cameraYaw=" << camera_.yawDegrees << '\n';
            file << "cameraPitch=" << camera_.pitchDegrees << '\n';
            file << "contentCategory=" << static_cast<int>(contentCategory_) << '\n';
            file << "statsDisplayMode=" << static_cast<int>(statsDisplayMode_) << '\n';
            file << "viewportMode=" << static_cast<int>(viewportMode_) << '\n';
            file << "gizmoMode=" << static_cast<int>(gizmoMode_) << '\n';
            file << "sceneCount=" << sceneNodes_.size() << '\n';

            for (size_t i = 0; i < sceneNodes_.size(); ++i)
            {
                const SceneNodeState& node = sceneNodes_[i];
                file << "scene." << i << ".kind=" << static_cast<int>(node.kind) << '\n';
                file << "scene." << i << ".name=" << node.name << '\n';
                file << "scene." << i << ".pos=" << node.transform.position[0] << ',' << node.transform.position[1] << ',' << node.transform.position[2] << '\n';
                file << "scene." << i << ".rot=" << node.transform.rotation[0] << ',' << node.transform.rotation[1] << ',' << node.transform.rotation[2] << '\n';
                file << "scene." << i << ".scl=" << node.transform.scale[0] << ',' << node.transform.scale[1] << ',' << node.transform.scale[2] << '\n';
                file << "scene." << i << ".asset=" << node.assetPath << '\n';
                file << "scene." << i << ".shader=" << node.material.shaderPath << '\n';
                file << "scene." << i << ".texBaseColor=" << node.material.baseColorTexture << '\n';
                file << "scene." << i << ".texNormal=" << node.material.normalTexture << '\n';
                file << "scene." << i << ".texMetallic=" << node.material.metallicTexture << '\n';
                file << "scene." << i << ".texRoughness=" << node.material.roughnessTexture << '\n';
                file << "scene." << i << ".texSpecular=" << node.material.specularTexture << '\n';
                file << "scene." << i << ".mobility=" << static_cast<int>(node.mobility) << '\n';
                file << "scene." << i << ".physicsSimulate=" << (node.physics.simulate ? 1 : 0) << '\n';
                file << "scene." << i << ".physicsParams="
                    << node.physics.mass << ','
                    << node.physics.friction << ','
                    << node.physics.restitution << ','
                    << node.physics.linearDamping << ','
                    << node.physics.angularDamping << '\n';
                file << "scene." << i << ".lightColor=" << node.light.color[0] << ',' << node.light.color[1] << ',' << node.light.color[2] << '\n';
                file << "scene." << i << ".lightParams=" << node.light.intensity << ',' << node.light.range << '\n';
                file << "scene." << i << ".lightTuning=" << node.light.sourceRadius << ',' << node.light.falloff << ',' << node.light.diffuseStrength << ',' << node.light.specularStrength << '\n';
                file << "scene." << i << ".lightSun=" << node.light.sunIntensity << ',' << node.light.sunSize << '\n';
                file << "scene." << i << ".skyHorizon=" << node.sky.horizonColor[0] << ',' << node.sky.horizonColor[1] << ',' << node.sky.horizonColor[2] << '\n';
                file << "scene." << i << ".skyGround=" << node.sky.groundColor[0] << ',' << node.sky.groundColor[1] << ',' << node.sky.groundColor[2] << '\n';
                file << "scene." << i << ".skyParams=" << node.sky.density << ',' << node.sky.haze << '\n';
            }

            return static_cast<bool>(file);
        }

        void LoadEditorState()
        {
            if (!currentProject_.IsValid())
            {
                return;
            }

            std::ifstream file(currentProject_.EditorStatePath());
            if (!file)
            {
                return;
            }

            try
            {
                std::string line;
                while (std::getline(file, line))
                {
                    const std::size_t equals = line.find('=');
                    if (equals == std::string::npos)
                    {
                        continue;
                    }

                    const std::string key = line.substr(0, equals);
                    const std::string value = line.substr(equals + 1);
                    if (key == "selected")
                    {
                        const int savedSelection = std::stoi(value);
                        if (IsValidSceneNodeIndex(savedSelection))
                        {
                            SetSingleSceneSelection(savedSelection, false);
                        }
                        else
                        {
                            ClearSceneSelection(false);
                        }
                    }
                    else if (key == "selectedContent")
                    {
                        selectedContentItem_ = std::max(0, std::stoi(value));
                    }
                    else if (key == "contentDrawer")
                    {
                        contentDrawerOpen_ = std::stoi(value) != 0;
                    }
                    else if (key == "contentSearch")
                    {
                        std::snprintf(contentSearch_.data(), contentSearch_.size(), "%s", value.c_str());
                    }
                    else if (key == "contentFolder")
                    {
                        std::filesystem::path savedContentFolder = std::filesystem::path(value).lexically_normal();
                        if (savedContentFolder.is_absolute())
                        {
                            savedContentFolder.clear();
                        }
                        contentFolder_ = savedContentFolder.generic_string();
                        if (contentFolder_ == "." || contentFolder_.rfind("../", 0) == 0 || contentFolder_ == "..")
                        {
                            contentFolder_.clear();
                        }
                    }
                    else if (key == "cameraPos")
                    {
                        std::sscanf(value.c_str(), "%f,%f,%f", &camera_.position[0], &camera_.position[1], &camera_.position[2]);
                    }
                    else if (key == "cameraYaw")
                    {
                        camera_.yawDegrees = std::stof(value);
                    }
                    else if (key == "cameraPitch")
                    {
                        camera_.pitchDegrees = std::stof(value);
                    }
                    else if (key == "contentCategory")
                    {
                        contentCategory_ = static_cast<ContentCategory>(std::clamp(std::stoi(value), 0, 6));
                    }
                    else if (key == "statsDisplayMode")
                    {
                        statsDisplayMode_ = static_cast<StatsDisplayMode>(std::clamp(std::stoi(value), 0, 2));
                    }
                    else if (key == "viewportMode")
                    {
                        viewportMode_ = static_cast<ViewportMode>(std::clamp(std::stoi(value), 0, 1));
                    }
                    else if (key == "gizmoMode")
                    {
                        gizmoMode_ = static_cast<GizmoMode>(std::clamp(std::stoi(value), 0, 2));
                    }
                    else if (key == "sceneCount")
                    {
                        const int sceneCount = std::max(1, std::stoi(value));
                        sceneNodes_.resize(static_cast<std::size_t>(sceneCount));
                        selectedSceneNodes_.assign(sceneNodes_.size(), false);
                    }
                    else if (key.rfind("scene.", 0) == 0)
                    {
                        const std::size_t dot = key.find('.', 6);
                        if (dot == std::string::npos)
                        {
                            continue;
                        }

                        const int index = std::stoi(key.substr(6, dot - 6));
                        if (index < 0 || static_cast<size_t>(index) >= sceneNodes_.size())
                        {
                            continue;
                        }

                        SceneNodeState& node = sceneNodes_[static_cast<size_t>(index)];
                        const std::string field = key.substr(dot + 1);
                        if (field == "kind")
                        {
                            if (index != kEditorCameraNodeIndex)
                            {
                                node.kind = static_cast<SceneNodeKind>(std::clamp(std::stoi(value), 0, 9));
                            }
                        }
                        else if (field == "name")
                        {
                            if (index != kEditorCameraNodeIndex)
                            {
                                node.name = value;
                            }
                        }
                        else if (field == "pos")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f", &node.transform.position[0], &node.transform.position[1], &node.transform.position[2]);
                        }
                        else if (field == "rot")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f", &node.transform.rotation[0], &node.transform.rotation[1], &node.transform.rotation[2]);
                        }
                        else if (field == "scl")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f", &node.transform.scale[0], &node.transform.scale[1], &node.transform.scale[2]);
                        }
                        else if (field == "asset")
                        {
                            node.assetPath = value;
                        }
                        else if (field == "shader")
                        {
                            node.material.shaderPath = value;
                        }
                        else if (field == "texBaseColor")
                        {
                            node.material.baseColorTexture = value;
                        }
                        else if (field == "texNormal")
                        {
                            node.material.normalTexture = value;
                        }
                        else if (field == "texMetallic")
                        {
                            node.material.metallicTexture = value;
                        }
                        else if (field == "texRoughness")
                        {
                            node.material.roughnessTexture = value;
                        }
                        else if (field == "texSpecular")
                        {
                            node.material.specularTexture = value;
                        }
                        else if (field == "mobility")
                        {
                            node.mobility = static_cast<NodeMobility>(std::clamp(std::stoi(value), 0, 1));
                        }
                        else if (field == "physicsSimulate")
                        {
                            node.physics.simulate = std::stoi(value) != 0;
                        }
                        else if (field == "physicsParams")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f,%f,%f",
                                &node.physics.mass,
                                &node.physics.friction,
                                &node.physics.restitution,
                                &node.physics.linearDamping,
                                &node.physics.angularDamping);
                        }
                        else if (field == "lightColor")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f",
                                &node.light.color[0],
                                &node.light.color[1],
                                &node.light.color[2]);
                        }
                        else if (field == "lightParams")
                        {
                            std::sscanf(value.c_str(), "%f,%f",
                                &node.light.intensity,
                                &node.light.range);
                        }
                        else if (field == "lightTuning")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f,%f",
                                &node.light.sourceRadius,
                                &node.light.falloff,
                                &node.light.diffuseStrength,
                                &node.light.specularStrength);
                        }
                        else if (field == "lightSun")
                        {
                            std::sscanf(value.c_str(), "%f,%f",
                                &node.light.sunIntensity,
                                &node.light.sunSize);
                        }
                        else if (field == "skyHorizon")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f",
                                &node.sky.horizonColor[0],
                                &node.sky.horizonColor[1],
                                &node.sky.horizonColor[2]);
                        }
                        else if (field == "skyGround")
                        {
                            std::sscanf(value.c_str(), "%f,%f,%f",
                                &node.sky.groundColor[0],
                                &node.sky.groundColor[1],
                                &node.sky.groundColor[2]);
                        }
                        else if (field == "skyParams")
                        {
                            std::sscanf(value.c_str(), "%f,%f",
                                &node.sky.density,
                                &node.sky.haze);
                        }
                    }
                }
            }
            catch (...)
            {
            }

            EnsureSelectionStorageMatchesSceneNodes();
            if (sceneNodes_.empty())
            {
                sceneNodes_.push_back(SceneNodeState{});
            }
            sceneNodes_[0].kind = SceneNodeKind::EditorCamera;
            sceneNodes_[0].name = "Editor Camera";
        }

        static constexpr int kEditorCameraNodeIndex = 0;
        static constexpr int kBuiltinSceneNodeCount = 1;

        bool IsValidSceneNodeIndex(int index) const
        {
            return index >= 0 && static_cast<std::size_t>(index) < sceneNodes_.size();
        }

        bool IsUserFacingSceneNodeIndex(int index) const
        {
            return IsValidSceneNodeIndex(index)
                && sceneNodes_[static_cast<std::size_t>(index)].kind != SceneNodeKind::EditorCamera;
        }

        void SanitizeSceneSelection()
        {
            if (selectedSceneNodes_.size() != sceneNodes_.size())
            {
                selectedSceneNodes_.assign(sceneNodes_.size(), false);
                selectedSceneNode_ = -1;
                selectionPivotSceneNode_ = -1;
                return;
            }

            for (std::size_t i = 0; i < selectedSceneNodes_.size(); ++i)
            {
                if (!IsUserFacingSceneNodeIndex(static_cast<int>(i)))
                {
                    selectedSceneNodes_[i] = false;
                }
            }

            if (!IsUserFacingSceneNodeIndex(selectedSceneNode_)
                || !selectedSceneNodes_[static_cast<std::size_t>(selectedSceneNode_)])
            {
                selectedSceneNode_ = -1;
            }

            if (!IsUserFacingSceneNodeIndex(selectionPivotSceneNode_)
                || !selectedSceneNodes_[static_cast<std::size_t>(selectionPivotSceneNode_)])
            {
                selectionPivotSceneNode_ = -1;
            }

            if (selectedSceneNode_ < 0)
            {
                for (std::size_t i = 0; i < selectedSceneNodes_.size(); ++i)
                {
                    if (selectedSceneNodes_[i] && IsUserFacingSceneNodeIndex(static_cast<int>(i)))
                    {
                        selectedSceneNode_ = static_cast<int>(i);
                        break;
                    }
                }
            }

            if (selectionPivotSceneNode_ < 0)
            {
                selectionPivotSceneNode_ = selectedSceneNode_;
            }
        }

        int PrimarySelectedSceneNodeIndex() const
        {
            if (IsUserFacingSceneNodeIndex(selectedSceneNode_) && selectedSceneNodes_[static_cast<std::size_t>(selectedSceneNode_)])
            {
                return selectedSceneNode_;
            }

            for (std::size_t i = 0; i < selectedSceneNodes_.size(); ++i)
            {
                if (selectedSceneNodes_[i] && IsUserFacingSceneNodeIndex(static_cast<int>(i)))
                {
                    return static_cast<int>(i);
                }
            }

            return -1;
        }

        bool HasSceneSelection() const
        {
            return PrimarySelectedSceneNodeIndex() >= 0;
        }

        bool IsSceneNodeSelected(int index) const
        {
            return IsUserFacingSceneNodeIndex(index) && selectedSceneNodes_[static_cast<std::size_t>(index)];
        }

        SceneNodeState* PrimarySelectedSceneNode()
        {
            const int index = PrimarySelectedSceneNodeIndex();
            if (!IsValidSceneNodeIndex(index))
            {
                return nullptr;
            }

            selectedSceneNode_ = index;
            return &sceneNodes_[static_cast<std::size_t>(index)];
        }

        const SceneNodeState* PrimarySelectedSceneNode() const
        {
            const int index = PrimarySelectedSceneNodeIndex();
            if (!IsValidSceneNodeIndex(index))
            {
                return nullptr;
            }

            return &sceneNodes_[static_cast<std::size_t>(index)];
        }

        void ClearSceneSelection(bool markDirty = false)
        {
            std::fill(selectedSceneNodes_.begin(), selectedSceneNodes_.end(), false);
            selectedSceneNode_ = -1;
            selectionPivotSceneNode_ = -1;
            if (markDirty)
            {
                MarkProjectDirty();
            }
        }

        void AddSceneSelection(int index, bool makePrimary = true, bool markDirty = true)
        {
            if (!IsUserFacingSceneNodeIndex(index))
            {
                return;
            }

            selectedSceneNodes_[static_cast<std::size_t>(index)] = true;
            if (makePrimary || selectedSceneNode_ < 0)
            {
                selectedSceneNode_ = index;
            }
            selectionPivotSceneNode_ = index;
            if (markDirty)
            {
                MarkProjectDirty();
            }
        }

        void SetSingleSceneSelection(int index, bool markDirty = true)
        {
            if (!IsUserFacingSceneNodeIndex(index))
            {
                ClearSceneSelection(markDirty);
                return;
            }

            std::fill(selectedSceneNodes_.begin(), selectedSceneNodes_.end(), false);
            selectedSceneNodes_[static_cast<std::size_t>(index)] = true;
            selectedSceneNode_ = index;
            selectionPivotSceneNode_ = index;
            if (markDirty)
            {
                MarkProjectDirty();
            }
        }

        void ToggleSceneSelection(int index)
        {
            if (!IsUserFacingSceneNodeIndex(index))
            {
                return;
            }

            const std::size_t storageIndex = static_cast<std::size_t>(index);
            selectedSceneNodes_[storageIndex] = !selectedSceneNodes_[storageIndex];
            if (selectedSceneNodes_[storageIndex])
            {
                selectedSceneNode_ = index;
                selectionPivotSceneNode_ = index;
            }
            else if (selectedSceneNode_ == index)
            {
                selectedSceneNode_ = PrimarySelectedSceneNodeIndex();
            }

            MarkProjectDirty();
        }

        void SelectSceneRange(int index)
        {
            if (!IsUserFacingSceneNodeIndex(index))
            {
                return;
            }

            const int rangeStart = IsUserFacingSceneNodeIndex(selectionPivotSceneNode_) ? selectionPivotSceneNode_ : index;
            const int first = std::min(rangeStart, index);
            const int last = std::max(rangeStart, index);
            for (int i = first; i <= last; ++i)
            {
                if (IsUserFacingSceneNodeIndex(i))
                {
                    selectedSceneNodes_[static_cast<std::size_t>(i)] = true;
                }
            }
            selectedSceneNode_ = index;
            MarkProjectDirty();
        }

        void ApplySceneSelectionClick(int index, bool ctrlDown, bool shiftDown)
        {
            if (!IsUserFacingSceneNodeIndex(index))
            {
                if (!ctrlDown && !shiftDown)
                {
                    ClearSceneSelection(true);
                }
                return;
            }

            if (shiftDown)
            {
                AddSceneSelection(index, true, true);
                return;
            }

            if (ctrlDown)
            {
                ToggleSceneSelection(index);
                return;
            }

            SetSingleSceneSelection(index);
        }

        bool IsBuiltinSceneNodeIndex(int index) const
        {
            return index >= 0 && index < kBuiltinSceneNodeCount;
        }

        bool IsSceneNodeRemovable(int index) const
        {
            return IsValidSceneNodeIndex(index) && !IsBuiltinSceneNodeIndex(index);
        }

        std::string NextSceneNodeName(SceneNodeKind kind) const
        {
            const char* baseName = "Object";
            switch (kind)
            {
            case SceneNodeKind::SceneCamera:
                baseName = "Camera";
                break;
            case SceneNodeKind::DynamicBox:
            case SceneNodeKind::StaticBox:
                baseName = "Cube";
                break;
            case SceneNodeKind::StaticMesh:
                baseName = "Static Mesh";
                break;
            case SceneNodeKind::DirectionalLight:
                baseName = "Directional Light";
                break;
            case SceneNodeKind::PointLight:
                baseName = "Point Light";
                break;
            case SceneNodeKind::SkyAtmosphere:
                baseName = "Sky Atmosphere";
                break;
            case SceneNodeKind::SkyLight:
                baseName = "Sky Light";
                break;
            default:
                break;
            }

            int suffix = 1;
            for (const SceneNodeState& node : sceneNodes_)
            {
                if (node.kind == kind
                    || ((kind == SceneNodeKind::StaticBox || kind == SceneNodeKind::DynamicBox)
                        && (node.kind == SceneNodeKind::StaticBox || node.kind == SceneNodeKind::DynamicBox)))
                {
                    ++suffix;
                }
            }

            return std::string(baseName) + " " + std::to_string(suffix);
        }

        TransformState DefaultAddedNodeTransform(SceneNodeKind kind) const
        {
            const Vec3f cameraPosition{ camera_.position[0], camera_.position[1], camera_.position[2] };
            const Vec3f cameraForward = GetCameraForward(camera_.yawDegrees, camera_.pitchDegrees);
            const Vec3f spawnPosition = cameraPosition + cameraForward * 6.0f;

            TransformState transform{};
            transform.position = { spawnPosition.x, spawnPosition.y, spawnPosition.z };
            transform.rotation = { 0.0f, 0.0f, 0.0f };
            transform.scale = { 1.0f, 1.0f, 1.0f };

            if (kind == SceneNodeKind::SceneCamera)
            {
                transform.rotation = { camera_.pitchDegrees, camera_.yawDegrees, 0.0f };
            }
            else if (kind == SceneNodeKind::StaticBox)
            {
                transform.position[1] = std::max(0.5f, transform.position[1]);
            }
            else if (kind == SceneNodeKind::DirectionalLight)
            {
                transform.position = { 0.0f, 6.0f, 0.0f };
                transform.rotation = { -45.0f, 35.0f, 0.0f };
            }
            else if (kind == SceneNodeKind::PointLight)
            {
                transform.position[1] = std::max(1.5f, transform.position[1]);
            }
            else if (kind == SceneNodeKind::SkyAtmosphere || kind == SceneNodeKind::SkyLight)
            {
                transform.position = { 0.0f, 3.0f, 0.0f };
                transform.scale = { 1.0f, 1.0f, 1.0f };
            }

            return transform;
        }

        std::filesystem::path DefaultShaderAbsolutePath() const
        {
            return currentProject_.ContentPath() / "Shaders" / "DefaultPbr.hlsl";
        }

        std::string DefaultShaderRelativePath() const
        {
            return "Shaders/DefaultPbr.hlsl";
        }

        MaterialState DefaultMaterialState() const
        {
            MaterialState material{};
            material.shaderPath = DefaultShaderRelativePath();
            return material;
        }

        NodeMobility DefaultMobility(SceneNodeKind kind) const
        {
            return kind == SceneNodeKind::DynamicBox ? NodeMobility::Movable : NodeMobility::Static;
        }

        PhysicsState DefaultPhysicsState(SceneNodeKind kind) const
        {
            PhysicsState physics{};
            physics.simulate = kind == SceneNodeKind::DynamicBox;
            return physics;
        }

        LightState DefaultLightState(SceneNodeKind kind) const
        {
            LightState light{};
            if (kind == SceneNodeKind::DirectionalLight)
            {
                light.intensity = 3.2f;
                light.range = 0.0f;
                light.sourceRadius = 0.55f;
                light.sunIntensity = 1.2f;
                light.sunSize = 0.006f;
            }
            else if (kind == SceneNodeKind::PointLight)
            {
                light.intensity = 8.0f;
                light.range = 10.0f;
                light.sourceRadius = 1.0f;
                light.falloff = 2.0f;
            }
            else if (kind == SceneNodeKind::SkyAtmosphere)
            {
                light.color = { 0.18f, 0.39f, 0.92f };
                light.intensity = 1.0f;
                light.range = 0.0f;
            }
            else if (kind == SceneNodeKind::SkyLight)
            {
                light.color = { 0.72f, 0.82f, 1.0f };
                light.intensity = 0.25f;
                light.range = 0.0f;
                light.diffuseStrength = 1.0f;
            }
            return light;
        }

        void PushUndoSnapshot()
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                return;
            }

            undoStack_.push_back(EditorUndoState{
                ++editorUndoSequence_,
                sceneNodes_,
                selectedSceneNodes_,
                selectedSceneNode_,
                selectionPivotSceneNode_,
                camera_,
                playSessionTransformBackup_ });
            if (undoStack_.size() > 64)
            {
                undoStack_.erase(undoStack_.begin());
            }
        }

        void BeginSceneEditTransaction()
        {
            if (sceneEditTransactionActive_)
            {
                return;
            }

            PushUndoSnapshot();
            sceneEditTransactionActive_ = true;
        }

        void PushStaticMeshEditorUndoSnapshot(const std::string& relativePath, const MeshCollisionSettings& settings)
        {
            if (relativePath.empty())
            {
                return;
            }

            staticMeshEditorUndoStack_.push_back(StaticMeshEditorUndoState{ ++editorUndoSequence_, relativePath, settings });
            if (staticMeshEditorUndoStack_.size() > 64)
            {
                staticMeshEditorUndoStack_.erase(staticMeshEditorUndoStack_.begin());
            }
        }

        void BeginStaticMeshEditorEditTransaction(const std::string& relativePath, const MeshCollisionSettings& settingsBeforeEdit)
        {
            if (staticMeshEditorEditTransactionActive_)
            {
                return;
            }

            PushStaticMeshEditorUndoSnapshot(relativePath, settingsBeforeEdit);
            staticMeshEditorEditTransactionActive_ = true;
        }

        void EndSceneEditTransactionIfIdle()
        {
            if (!sceneEditTransactionActive_)
            {
                return;
            }

            if (!ImGui::IsAnyItemActive() && !ImGuizmo::IsUsing())
            {
                sceneEditTransactionActive_ = false;
            }
        }

        void EndStaticMeshEditorEditTransactionIfIdle()
        {
            if (!staticMeshEditorEditTransactionActive_)
            {
                return;
            }

            if (!ImGui::IsAnyItemActive() && !ImGuizmo::IsUsing())
            {
                staticMeshEditorEditTransactionActive_ = false;
            }
        }

        bool UndoLastEditorChange()
        {
            if (undoStack_.empty() || viewportMode_ == ViewportMode::Play)
            {
                return false;
            }

            const EditorUndoState snapshot = undoStack_.back();
            undoStack_.pop_back();
            sceneNodes_ = snapshot.sceneNodes;
            selectedSceneNodes_ = snapshot.selectedSceneNodes;
            selectedSceneNode_ = snapshot.selectedSceneNode;
            selectionPivotSceneNode_ = snapshot.selectionPivotSceneNode;
            camera_ = snapshot.camera;
            playSessionTransformBackup_ = snapshot.playSessionTransformBackup;
            EnsureSelectionStorageMatchesSceneNodes();
            physics_.ClearSceneBodies();
            SyncCameraNodeFromCameraState();
            sceneEditTransactionActive_ = false;
            MarkProjectDirty();
            return true;
        }

        bool UndoLastStaticMeshEditorChange()
        {
            if (staticMeshEditorUndoStack_.empty())
            {
                return false;
            }

            const StaticMeshEditorUndoState snapshot = staticMeshEditorUndoStack_.back();
            staticMeshEditorUndoStack_.pop_back();
            if (snapshot.assetPath.empty())
            {
                return false;
            }

            meshCollisionSettings_[MeshAssetSettingsKey(snapshot.assetPath)] = snapshot.settings;
            SaveMeshCollisionSettings(snapshot.assetPath, snapshot.settings);
            RebuildPhysicsBodiesIfPlaying();
            staticMeshEditorEditTransactionActive_ = false;
            MarkProjectDirty();
            return true;
        }

        bool UndoMostRecentEditorChange()
        {
            const std::uint64_t sceneSequence = undoStack_.empty() ? 0 : undoStack_.back().sequence;
            const std::uint64_t staticMeshSequence = staticMeshEditorUndoStack_.empty() ? 0 : staticMeshEditorUndoStack_.back().sequence;
            if (sceneSequence == 0 && staticMeshSequence == 0)
            {
                return false;
            }

            if (staticMeshSequence > sceneSequence)
            {
                return UndoLastStaticMeshEditorChange();
            }

            return UndoLastEditorChange();
        }

        void AddSceneNode(SceneNodeKind kind)
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                return;
            }

            PushUndoSnapshot();
            SceneNodeState node{};
            node.kind = kind;
            node.name = NextSceneNodeName(kind);
            node.transform = DefaultAddedNodeTransform(kind);
            node.material = DefaultMaterialState();
            node.light = DefaultLightState(kind);
            node.mobility = DefaultMobility(kind);
            node.physics = DefaultPhysicsState(kind);
            sceneNodes_.push_back(std::move(node));
            selectedSceneNodes_.push_back(false);
            SetSingleSceneSelection(static_cast<int>(sceneNodes_.size()) - 1, false);
            MarkProjectDirty();
        }

        void AddStaticMeshNode(const std::string& assetPath)
        {
            if (viewportMode_ == ViewportMode::Play || assetPath.empty())
            {
                return;
            }

            PushUndoSnapshot();
            SceneNodeState node{};
            node.kind = SceneNodeKind::StaticMesh;
            node.name = NextSceneNodeName(SceneNodeKind::StaticMesh);
            node.transform = DefaultAddedNodeTransform(SceneNodeKind::StaticMesh);
            node.assetPath = assetPath;
            node.material = DefaultMaterialState();
            const MeshCollisionSettings& meshSettings = MeshCollisionSettingsForAsset(assetPath);
            node.transform.scale = meshSettings.defaultScale;
            if (!meshSettings.defaultShaderPath.empty())
            {
                node.material.shaderPath = meshSettings.defaultShaderPath;
            }
            node.mobility = DefaultMobility(SceneNodeKind::StaticMesh);
            node.physics = DefaultPhysicsState(SceneNodeKind::StaticMesh);
            sceneNodes_.push_back(std::move(node));
            selectedSceneNodes_.push_back(false);
            SetSingleSceneSelection(static_cast<int>(sceneNodes_.size()) - 1, false);
            MarkProjectDirty();
        }

        void DeleteSelectedSceneNodes()
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                return;
            }

            std::vector<int> removableIndices;
            for (int index = 0; index < static_cast<int>(sceneNodes_.size()); ++index)
            {
                if (IsSceneNodeSelected(index) && IsSceneNodeRemovable(index))
                {
                    removableIndices.push_back(index);
                }
            }

            if (removableIndices.empty())
            {
                return;
            }

            PushUndoSnapshot();
            std::sort(removableIndices.begin(), removableIndices.end(), std::greater<int>());
            for (int index : removableIndices)
            {
                sceneNodes_.erase(sceneNodes_.begin() + index);
                selectedSceneNodes_.erase(selectedSceneNodes_.begin() + index);
            }
            ClearSceneSelection(false);
            MarkProjectDirty();
        }

        void SyncCameraNodeFromCameraState()
        {
            SceneNodeState& node = sceneNodes_[kEditorCameraNodeIndex];
            node.transform.position = camera_.position;
            node.transform.rotation = { camera_.pitchDegrees, camera_.yawDegrees, 0.0f };
            node.transform.scale = { 1.0f, 1.0f, 1.0f };
        }

        void ApplyCameraNodeToCameraState()
        {
            const SceneNodeState& node = sceneNodes_[kEditorCameraNodeIndex];
            camera_.position = node.transform.position;
            camera_.yawDegrees = node.transform.rotation[1];
            camera_.pitchDegrees = std::clamp(node.transform.rotation[0], -89.0f, 89.0f);
        }

        void SyncSimulatedSceneNodesFromPhysics()
        {
            if (!physics_.IsInitialized())
            {
                return;
            }

            for (std::size_t index = 0; index < sceneNodes_.size(); ++index)
            {
                SceneNodeState& node = sceneNodes_[index];
                if (!IsPhysicsConfigurableNodeKind(node.kind) || !node.physics.simulate)
                {
                    continue;
                }

                TransformState physicsTransform = node.transform;
                if (physics_.TryGetSceneBodyTransform(static_cast<int>(index), physicsTransform))
                {
                    node.transform.position = physicsTransform.position;
                    node.transform.rotation = physicsTransform.rotation;
                }
            }
        }

        void ApplySceneNodeToRuntime(int index)
        {
            if (!IsValidSceneNodeIndex(index))
            {
                return;
            }

            const SceneNodeState& node = sceneNodes_[static_cast<std::size_t>(index)];
            if (IsPhysicsConfigurableNodeKind(node.kind) && node.physics.simulate)
            {
                physics_.SetSceneBodyTransform(index, node.transform);
            }
        }

        void SyncRuntimeSceneNodes()
        {
            SyncCameraNodeFromCameraState();
            if (viewportMode_ == ViewportMode::Play)
            {
                SyncSimulatedSceneNodesFromPhysics();
            }
        }

        bool SupportsPositionEditing(const SceneNodeState& node) const
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                return false;
            }

            return node.kind == SceneNodeKind::EditorCamera
                || node.kind == SceneNodeKind::SceneCamera
                || node.kind == SceneNodeKind::DynamicBox
                || node.kind == SceneNodeKind::StaticBox
                || node.kind == SceneNodeKind::StaticMesh
                || node.kind == SceneNodeKind::DirectionalLight
                || node.kind == SceneNodeKind::PointLight;
        }

        bool SupportsRotationEditing(const SceneNodeState& node) const
        {
            return viewportMode_ == ViewportMode::Edit
                && (node.kind == SceneNodeKind::EditorCamera
                    || node.kind == SceneNodeKind::SceneCamera
                    || node.kind == SceneNodeKind::DynamicBox
                    || node.kind == SceneNodeKind::StaticBox
                    || node.kind == SceneNodeKind::StaticMesh
                    || node.kind == SceneNodeKind::DirectionalLight);
        }

        bool SupportsScaleEditing(const SceneNodeState& node) const
        {
            return viewportMode_ == ViewportMode::Edit && (
                node.kind == SceneNodeKind::DynamicBox
                || node.kind == SceneNodeKind::StaticBox
                || node.kind == SceneNodeKind::StaticMesh);
        }

        Vec3f SceneNodeWorldPosition(int index, const SceneNodeState& node) const
        {
            if (IsPhysicsConfigurableNodeKind(node.kind) && node.physics.simulate && viewportMode_ == ViewportMode::Play)
            {
                TransformState physicsTransform = node.transform;
                if (physics_.TryGetSceneBodyTransform(index, physicsTransform))
                {
                    return Vec3f{ physicsTransform.position[0], physicsTransform.position[1], physicsTransform.position[2] };
                }
            }

            return Vec3f{ node.transform.position[0], node.transform.position[1], node.transform.position[2] };
        }

        bool ComputeSceneNodeScreenBounds(
            const SceneNodeState& node,
            const TransformState& transform,
            const Mat4f& viewProj,
            const ImVec2& canvasPos,
            const ImVec2& canvasSize,
            ImVec2& outMin,
            ImVec2& outMax) const
        {
            const Mat4f modelMatrix = ComposeTransform(transform);
            float minX = FLT_MAX;
            float minY = FLT_MAX;
            float maxX = -FLT_MAX;
            float maxY = -FLT_MAX;
            bool anyProjectedPoint = false;

            auto projectPoint = [&](const Vec3f& localPoint)
                {
                    const Vec3f worldPoint = ExtractPoint3(TransformPoint(localPoint, modelMatrix));
                    ImVec2 screenPoint{};
                    if (!ProjectToViewport(worldPoint, viewProj, canvasPos, canvasSize, screenPoint))
                    {
                        return;
                    }

                    anyProjectedPoint = true;
                    minX = std::min(minX, screenPoint.x);
                    minY = std::min(minY, screenPoint.y);
                    maxX = std::max(maxX, screenPoint.x);
                    maxY = std::max(maxY, screenPoint.y);
                };

            switch (node.kind)
            {
            case SceneNodeKind::PhysicsFloor:
            case SceneNodeKind::DynamicBox:
            case SceneNodeKind::StaticBox:
                for (const Vec3f& corner : kUnitCubeCorners)
                {
                    projectPoint(corner);
                }
                break;
            case SceneNodeKind::StaticMesh:
            {
                Bounds3f meshBounds{};
                if (renderer_.TryGetMeshLocalBounds(currentProject_.ContentPath(), node.assetPath, meshBounds) && meshBounds.valid)
                {
                    for (const Vec3f& corner : BoundsCorners(meshBounds))
                    {
                        projectPoint(corner);
                    }
                }
                else
                {
                    for (const Vec3f& corner : kUnitCubeCorners)
                    {
                        projectPoint(corner);
                    }
                }
                break;
            }
            case SceneNodeKind::SceneCamera:
                for (const Vec3f& point : kCameraGlyphLocalPoints)
                {
                    projectPoint(point);
                }
                break;
            case SceneNodeKind::DirectionalLight:
                projectPoint(Vec3f{ 0.0f, 0.0f, 0.0f });
                projectPoint(Vec3f{ 0.0f, 0.0f, 1.8f });
                break;
            case SceneNodeKind::PointLight:
            {
                const float radius = std::clamp(node.light.range * 0.08f, 0.25f, 1.4f);
                projectPoint(Vec3f{ -radius, 0.0f, 0.0f });
                projectPoint(Vec3f{ radius, 0.0f, 0.0f });
                projectPoint(Vec3f{ 0.0f, -radius, 0.0f });
                projectPoint(Vec3f{ 0.0f, radius, 0.0f });
                projectPoint(Vec3f{ 0.0f, 0.0f, -radius });
                projectPoint(Vec3f{ 0.0f, 0.0f, radius });
                break;
            }
            case SceneNodeKind::SkyAtmosphere:
            case SceneNodeKind::SkyLight:
                projectPoint(Vec3f{ -0.8f, 0.0f, 0.0f });
                projectPoint(Vec3f{ 0.8f, 0.0f, 0.0f });
                projectPoint(Vec3f{ 0.0f, -0.8f, 0.0f });
                projectPoint(Vec3f{ 0.0f, 0.8f, 0.0f });
                break;
            default:
                break;
            }

            if (!anyProjectedPoint)
            {
                return false;
            }

            float padding = 12.0f;
            switch (node.kind)
            {
            case SceneNodeKind::DynamicBox:
                padding = 16.0f;
                break;
            case SceneNodeKind::SceneCamera:
                padding = 14.0f;
                break;
            case SceneNodeKind::StaticBox:
            case SceneNodeKind::StaticMesh:
                padding = 16.0f;
                break;
            case SceneNodeKind::DirectionalLight:
            case SceneNodeKind::PointLight:
            case SceneNodeKind::SkyAtmosphere:
            case SceneNodeKind::SkyLight:
                padding = 18.0f;
                break;
            case SceneNodeKind::PhysicsFloor:
                padding = 10.0f;
                break;
            }

            outMin = ImVec2(minX - padding, minY - padding);
            outMax = ImVec2(maxX + padding, maxY + padding);
            return true;
        }

        TransformState SceneNodeDisplayTransform(int index, const SceneNodeState& node) const
        {
            TransformState transform = node.transform;
            if (IsPhysicsConfigurableNodeKind(node.kind) && node.physics.simulate && viewportMode_ == ViewportMode::Play)
            {
                TransformState physicsTransform = transform;
                if (physics_.TryGetSceneBodyTransform(index, physicsTransform))
                {
                    transform.position = physicsTransform.position;
                    transform.rotation = physicsTransform.rotation;
                }
            }
            return transform;
        }

        void ApplySceneNodeEdits(SceneNodeState& node)
        {
            switch (node.kind)
            {
            case SceneNodeKind::EditorCamera:
                ApplyCameraNodeToCameraState();
                break;
            case SceneNodeKind::SceneCamera:
            case SceneNodeKind::StaticBox:
            case SceneNodeKind::StaticMesh:
                break;
            case SceneNodeKind::DynamicBox:
            {
                const auto it = std::find_if(sceneNodes_.begin(), sceneNodes_.end(),
                    [&node](const SceneNodeState& candidate)
                    {
                        return &candidate == &node;
                    });
                if (it != sceneNodes_.end())
                {
                    ApplySceneNodeToRuntime(static_cast<int>(std::distance(sceneNodes_.begin(), it)));
                }
                break;
            }
            case SceneNodeKind::PhysicsFloor:
            default:
                break;
            }
        }

        void SetViewportMode(ViewportMode mode)
        {
            if (viewportMode_ == mode)
            {
                return;
            }

            if (mode == ViewportMode::Edit)
            {
                SyncSimulatedSceneNodesFromPhysics();
                physics_.ClearSceneBodies();
            }

            viewportMode_ = mode;
            simulationPaused_ = false;
            MarkProjectDirty();
        }

        bool IsSimulationPaused() const
        {
            return viewportMode_ == ViewportMode::Play && simulationPaused_;
        }

        const char* SimulationStatusLabel() const
        {
            if (viewportMode_ != ViewportMode::Play)
            {
                return "Stopped";
            }

            return simulationPaused_ ? "Paused" : "Playing";
        }

        void StartSimulation()
        {
            if (viewportMode_ != ViewportMode::Play)
            {
                playSessionTransformBackup_.clear();
                playSessionTransformBackup_.reserve(sceneNodes_.size());
                for (const SceneNodeState& node : sceneNodes_)
                {
                    playSessionTransformBackup_.push_back(node.transform);
                }
                EnsureMeshCollisionSettingsLoadedForScene();
                physics_.RebuildSceneBodies(sceneNodes_, currentProject_.ContentPath(), meshCollisionSettings_);
                SetViewportMode(ViewportMode::Play);
            }

            simulationPaused_ = false;
            MarkProjectDirty();
        }

        void PauseSimulation()
        {
            if (viewportMode_ != ViewportMode::Play)
            {
                return;
            }

            simulationPaused_ = true;
            MarkProjectDirty();
        }

        void StopSimulation()
        {
            if (viewportMode_ != ViewportMode::Play)
            {
                return;
            }

            viewportMode_ = ViewportMode::Edit;
            simulationPaused_ = false;
            if (playSessionTransformBackup_.size() == sceneNodes_.size())
            {
                for (std::size_t index = 0; index < sceneNodes_.size(); ++index)
                {
                    sceneNodes_[index].transform = playSessionTransformBackup_[index];
                }
            }
            playSessionTransformBackup_.clear();
            physics_.ClearSceneBodies();
            MarkProjectDirty();
        }

        std::size_t SelectedSceneNodeCount() const
        {
            std::size_t count = 0;
            for (std::size_t i = 0; i < selectedSceneNodes_.size(); ++i)
            {
                if (selectedSceneNodes_[i] && IsUserFacingSceneNodeIndex(static_cast<int>(i)))
                {
                    ++count;
                }
            }
            return count;
        }

        bool IsCtrlModifierDown() const
        {
            return (GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0 || (GetAsyncKeyState(VK_RCONTROL) & 0x8000) != 0;
        }

        bool IsShiftModifierDown() const
        {
            return (GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0 || (GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0;
        }

        ImGuizmo::OPERATION CurrentImGuizmoOperation() const
        {
            switch (gizmoMode_)
            {
            case GizmoMode::Translate:
                return ImGuizmo::TRANSLATE;
            case GizmoMode::Rotate:
                return ImGuizmo::ROTATE;
            case GizmoMode::Scale:
                return ImGuizmo::SCALE;
            default:
                return ImGuizmo::TRANSLATE;
            }
        }

        void UpdateViewportGizmoHotkeys(bool viewportHovered)
        {
            if (!viewportHovered || viewportCameraActive_ || viewportMode_ == ViewportMode::Play)
            {
                return;
            }

            ImGuiIO& io = ImGui::GetIO();
            if (IsCtrlModifierDown() || io.WantTextInput)
            {
                return;
            }

            if (ImGui::IsKeyPressed(ImGuiKey_W, false) && gizmoMode_ != GizmoMode::Translate)
            {
                gizmoMode_ = GizmoMode::Translate;
                MarkProjectDirty();
            }
            if (ImGui::IsKeyPressed(ImGuiKey_R, false) && gizmoMode_ != GizmoMode::Rotate)
            {
                gizmoMode_ = GizmoMode::Rotate;
                MarkProjectDirty();
            }
            if (ImGui::IsKeyPressed(ImGuiKey_S, false) && gizmoMode_ != GizmoMode::Scale)
            {
                gizmoMode_ = GizmoMode::Scale;
                MarkProjectDirty();
            }
        }

        void UpdateStaticMeshEditorGizmoHotkeys(bool previewHovered)
        {
            if (!previewHovered || staticMeshPreviewCameraActive_)
            {
                return;
            }

            ImGuiIO& io = ImGui::GetIO();
            if (IsCtrlModifierDown() || io.WantTextInput)
            {
                return;
            }

            if (ImGui::IsKeyPressed(ImGuiKey_W, false) && gizmoMode_ != GizmoMode::Translate)
            {
                gizmoMode_ = GizmoMode::Translate;
                MarkProjectDirty();
            }
            if (ImGui::IsKeyPressed(ImGuiKey_R, false) && gizmoMode_ != GizmoMode::Rotate)
            {
                gizmoMode_ = GizmoMode::Rotate;
                MarkProjectDirty();
            }
            if (ImGui::IsKeyPressed(ImGuiKey_S, false) && gizmoMode_ != GizmoMode::Scale)
            {
                gizmoMode_ = GizmoMode::Scale;
                MarkProjectDirty();
            }
        }

        int PickSceneNodeFromViewportClick(const ImVec2& canvasPos, const ImVec2& canvasSize, const ImVec2& clickPosition)
        {
            if (canvasSize.x <= 1.0f || canvasSize.y <= 1.0f
                || clickPosition.x < canvasPos.x || clickPosition.y < canvasPos.y
                || clickPosition.x > canvasPos.x + canvasSize.x || clickPosition.y > canvasPos.y + canvasSize.y)
            {
                return -1;
            }

            const Vec3f cameraPosition{ camera_.position[0], camera_.position[1], camera_.position[2] };
            const Vec3f cameraForward = GetCameraForward(camera_.yawDegrees, camera_.pitchDegrees);
            const Mat4f viewMatrix = LookAtLH(cameraPosition, cameraPosition + cameraForward, Vec3f{ 0.0f, 1.0f, 0.0f });
            const Mat4f projectionMatrix = PerspectiveFovLH(65.0f, std::max(0.001f, canvasSize.x) / std::max(0.001f, canvasSize.y), 0.1f, 500.0f);
            const Mat4f viewProj = Multiply(projectionMatrix, viewMatrix);
            const Mat4f inverseViewProj = InverseMatrix(viewProj);

            const float ndcX = ((clickPosition.x - canvasPos.x) / canvasSize.x) * 2.0f - 1.0f;
            const float ndcY = (1.0f - ((clickPosition.y - canvasPos.y) / canvasSize.y)) * 2.0f - 1.0f;

            Vec3f nearPoint{};
            Vec3f farPoint{};
            if (!TryExtractHomogeneousPoint3(TransformPoint(Vec3f{ ndcX, ndcY, 0.0f }, inverseViewProj), nearPoint)
                || !TryExtractHomogeneousPoint3(TransformPoint(Vec3f{ ndcX, ndcY, 1.0f }, inverseViewProj), farPoint))
            {
                return -1;
            }

            const Vec3f rayOriginWorld = cameraPosition;
            const Vec3f rayDirectionWorld = Normalize(farPoint - nearPoint);
            if (LengthSquared(rayDirectionWorld) <= 0.000001f)
            {
                return -1;
            }

            Bounds3f unitCubeBounds{};
            for (const Vec3f& corner : kUnitCubeCorners)
            {
                ExpandBounds(unitCubeBounds, corner);
            }

            int bestIndex = -1;
            float bestDistanceSquared = FLT_MAX;

            auto considerWorldHit = [&](int nodeIndex, const Vec3f& worldHit)
                {
                    const float distanceSquared = LengthSquared(worldHit - rayOriginWorld);
                    if (distanceSquared < bestDistanceSquared)
                    {
                        bestDistanceSquared = distanceSquared;
                        bestIndex = nodeIndex;
                    }
                };

            auto makeLocalRay = [&](const Mat4f& inverseModel, Vec3f& outOrigin, Vec3f& outDirection) -> bool
                {
                    if (!TryExtractHomogeneousPoint3(TransformPoint(rayOriginWorld, inverseModel), outOrigin))
                    {
                        return false;
                    }

                    outDirection = Normalize(TransformVector(rayDirectionWorld, inverseModel));
                    return LengthSquared(outDirection) > 0.000001f;
                };

            auto tryRaycastLocalBounds = [&](int nodeIndex, const Mat4f& modelMatrix, const Bounds3f& localBounds)
                {
                    const Mat4f inverseModel = InverseMatrix(modelMatrix);
                    Vec3f rayOriginLocal{};
                    Vec3f rayDirectionLocal{};
                    if (!makeLocalRay(inverseModel, rayOriginLocal, rayDirectionLocal))
                    {
                        return;
                    }

                    float localDistance = 0.0f;
                    if (!RayIntersectsBounds(rayOriginLocal, rayDirectionLocal, localBounds, localDistance))
                    {
                        return;
                    }

                    Vec3f worldHit{};
                    if (TryExtractHomogeneousPoint3(TransformPoint(rayOriginLocal + rayDirectionLocal * localDistance, modelMatrix), worldHit))
                    {
                        considerWorldHit(nodeIndex, worldHit);
                    }
                };

            for (std::size_t i = 0; i < sceneNodes_.size(); ++i)
            {
                if (!IsUserFacingSceneNodeIndex(static_cast<int>(i)))
                {
                    continue;
                }

                const SceneNodeState& node = sceneNodes_[i];
                const TransformState transform = SceneNodeDisplayTransform(static_cast<int>(i), node);
                const Mat4f modelMatrix = ComposeTransform(transform);

                if (node.kind == SceneNodeKind::PhysicsFloor
                    || node.kind == SceneNodeKind::DynamicBox
                    || node.kind == SceneNodeKind::StaticBox)
                {
                    tryRaycastLocalBounds(static_cast<int>(i), modelMatrix, unitCubeBounds);
                    continue;
                }

                if (node.kind == SceneNodeKind::StaticMesh)
                {
                    const Mat4f inverseModel = InverseMatrix(modelMatrix);
                    Vec3f rayOriginLocal{};
                    Vec3f rayDirectionLocal{};
                    Vec3f hitLocal{};
                    bool shouldTestTriangles = false;
                    if (makeLocalRay(inverseModel, rayOriginLocal, rayDirectionLocal)
                        && !node.assetPath.empty())
                    {
                        shouldTestTriangles = true;

                        Bounds3f meshBounds{};
                        if (renderer_.TryGetMeshLocalBounds(currentProject_.ContentPath(), node.assetPath, meshBounds) && meshBounds.valid)
                        {
                            float localBoundsDistance = 0.0f;
                            shouldTestTriangles = RayIntersectsBounds(rayOriginLocal, rayDirectionLocal, meshBounds, localBoundsDistance);
                            if (shouldTestTriangles)
                            {
                                Vec3f boundsWorldHit{};
                                if (TryExtractHomogeneousPoint3(TransformPoint(rayOriginLocal + rayDirectionLocal * localBoundsDistance, modelMatrix), boundsWorldHit)
                                    && LengthSquared(boundsWorldHit - rayOriginWorld) >= bestDistanceSquared)
                                {
                                    shouldTestTriangles = false;
                                }
                            }
                        }

                        if (shouldTestTriangles
                            && renderer_.TryRaycastMesh(currentProject_.ContentPath(), node.assetPath, rayOriginLocal, rayDirectionLocal, hitLocal))
                        {
                            Vec3f worldHit{};
                            if (TryExtractHomogeneousPoint3(TransformPoint(hitLocal, modelMatrix), worldHit))
                            {
                                considerWorldHit(static_cast<int>(i), worldHit);
                            }
                        }
                    }
                    continue;
                }

                ImVec2 screenCenter{};
                if (!ProjectToViewport(
                    Vec3f{ transform.position[0], transform.position[1], transform.position[2] },
                    viewProj,
                    canvasPos,
                    canvasSize,
                    screenCenter))
                {
                    continue;
                }

                float threshold = 26.0f;
                if (node.kind == SceneNodeKind::PhysicsFloor)
                {
                    threshold = 18.0f;
                }
                else if (node.kind == SceneNodeKind::SceneCamera)
                {
                    threshold = 32.0f;
                }
                else if (node.kind == SceneNodeKind::DynamicBox || node.kind == SceneNodeKind::StaticBox)
                {
                    threshold = 40.0f;
                }
                else if (node.kind == SceneNodeKind::StaticMesh)
                {
                    threshold = 42.0f;
                }
                else if (node.kind == SceneNodeKind::DirectionalLight || node.kind == SceneNodeKind::PointLight)
                {
                    threshold = 34.0f;
                }
                else if (node.kind == SceneNodeKind::SkyAtmosphere || node.kind == SceneNodeKind::SkyLight)
                {
                    threshold = 34.0f;
                }

                const float dx = clickPosition.x - screenCenter.x;
                const float dy = clickPosition.y - screenCenter.y;
                const float distance = std::sqrt(dx * dx + dy * dy);
                if (distance <= threshold)
                {
                    considerWorldHit(static_cast<int>(i), Vec3f{ transform.position[0], transform.position[1], transform.position[2] });
                }
            }

            return bestIndex;
        }

        void HandleViewportSelection(const ImVec2& canvasPos, const ImVec2& canvasSize, bool viewportHovered, bool blockSelection)
        {
            if (!viewportHovered || viewportCameraActive_ || blockSelection || ImGuizmo::IsUsing() || ImGuizmo::IsOver())
            {
                return;
            }

            if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                return;
            }

            ImGuiIO& io = ImGui::GetIO();
            const bool ctrlDown = IsCtrlModifierDown();
            const bool shiftDown = IsShiftModifierDown();
            const int pickedIndex = PickSceneNodeFromViewportClick(canvasPos, canvasSize, io.MousePos);
            if (pickedIndex < 0)
            {
                if (!ctrlDown && !shiftDown)
                {
                    ClearSceneSelection(true);
                }
                return;
            }

            if (shiftDown)
            {
                AddSceneSelection(pickedIndex, true, true);
                return;
            }

            if (ctrlDown)
            {
                ToggleSceneSelection(pickedIndex);
                return;
            }

            SetSingleSceneSelection(pickedIndex);
        }

        bool DrawViewportImGuizmo(const ImVec2& canvasPos, const ImVec2& canvasSize)
        {
            if (viewportMode_ == ViewportMode::Play || SelectedSceneNodeCount() != 1)
            {
                return false;
            }

            SceneNodeState* node = PrimarySelectedSceneNode();
            if (node == nullptr)
            {
                return false;
            }

            if (!(SupportsPositionEditing(*node) || SupportsRotationEditing(*node) || SupportsScaleEditing(*node)))
            {
                return false;
            }

            // Resolve a valid operation BEFORE touching ImGuizmo state.
            // If the current tool is unsupported for this node, fall back to the
            // first operation the node does support rather than returning false
            // after SetDrawlist/SetRect have already been called.
            ImGuizmo::OPERATION operation = CurrentImGuizmoOperation();
            if (operation == ImGuizmo::TRANSLATE && !SupportsPositionEditing(*node))
            {
                if (SupportsRotationEditing(*node))      operation = ImGuizmo::ROTATE;
                else if (SupportsScaleEditing(*node))    operation = ImGuizmo::SCALE;
                else                                     return false;
            }
            else if (operation == ImGuizmo::ROTATE && !SupportsRotationEditing(*node))
            {
                if (SupportsPositionEditing(*node))      operation = ImGuizmo::TRANSLATE;
                else if (SupportsScaleEditing(*node))    operation = ImGuizmo::SCALE;
                else                                     return false;
            }
            else if (operation == ImGuizmo::SCALE && !SupportsScaleEditing(*node))
            {
                if (SupportsPositionEditing(*node))      operation = ImGuizmo::TRANSLATE;
                else if (SupportsRotationEditing(*node)) operation = ImGuizmo::ROTATE;
                else                                     return false;
            }

            const Vec3f cameraPosition{ camera_.position[0], camera_.position[1], camera_.position[2] };
            const Vec3f cameraForward = GetCameraForward(camera_.yawDegrees, camera_.pitchDegrees);
            const Mat4f viewMatrix = LookAtLH(cameraPosition, cameraPosition + cameraForward, Vec3f{ 0.0f, 1.0f, 0.0f });
            const Mat4f projectionMatrix = PerspectiveFovLH(65.0f, std::max(0.001f, canvasSize.x) / std::max(0.001f, canvasSize.y), 0.1f, 500.0f);
            const TransformState displayTransform = SceneNodeDisplayTransform(PrimarySelectedSceneNodeIndex(), *node);

            float view[16]{};
            float projection[16]{};
            float model[16]{};
            float delta[16]{};
            ToColumnMajorMatrix(viewMatrix, view);
            ToColumnMajorMatrix(projectionMatrix, projection);
            ToColumnMajorMatrix(ComposeTransform(displayTransform), model);

            ImGuizmo::SetOrthographic(false);
            ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
            ImGuizmo::SetRect(canvasPos.x, canvasPos.y, canvasSize.x, canvasSize.y);
            ImGuizmo::Enable(true);
            ImGuizmo::AllowAxisFlip(false);

            ImGuizmo::PushID("ViewportGizmo");
            ImGuizmo::Manipulate(view, projection, operation, ImGuizmo::LOCAL, model, delta);
            if (ImGuizmo::IsUsing())
            {
                BeginSceneEditTransaction();
                if (operation == ImGuizmo::ROTATE)
                {
                    float deltaTranslation[3]{};
                    float deltaRotation[3]{};
                    float deltaScale[3]{};
                    ImGuizmo::DecomposeMatrixToComponents(delta, deltaTranslation, deltaRotation, deltaScale);
                    node->transform.rotation[0] = NormalizeDegrees(node->transform.rotation[0] + deltaRotation[0]);
                    node->transform.rotation[1] = NormalizeDegrees(node->transform.rotation[1] + deltaRotation[1]);
                    node->transform.rotation[2] = NormalizeDegrees(node->transform.rotation[2] + deltaRotation[2]);
                }
                else
                {
                    const TransformState newTransform = TransformFromColumnMajorMatrix(model);
                    if (operation == ImGuizmo::TRANSLATE)
                    {
                        node->transform.position = newTransform.position;
                    }
                    else if (operation == ImGuizmo::SCALE)
                    {
                        node->transform.scale[0] = std::max(0.05f, newTransform.scale[0]);
                        node->transform.scale[1] = std::max(0.05f, newTransform.scale[1]);
                        node->transform.scale[2] = std::max(0.05f, newTransform.scale[2]);
                    }
                    else
                    {
                        node->transform = newTransform;
                    }
                }
                if (node->kind == SceneNodeKind::EditorCamera)
                {
                    node->transform.scale = { 1.0f, 1.0f, 1.0f };
                }
                ApplySceneNodeEdits(*node);
                MarkProjectDirty();
            }

            const bool usingGizmo = ImGuizmo::IsUsing();
            ImGuizmo::PopID();
            return usingGizmo;
        }

        bool EnsureDefaultShaderAsset()
        {
            if (!currentProject_.IsValid())
            {
                return false;
            }

            std::error_code ec;
            const std::filesystem::path shaderDirectory = currentProject_.ContentPath() / "Shaders";
            std::filesystem::create_directories(shaderDirectory, ec);
            if (ec)
            {
                return false;
            }

            const std::filesystem::path shaderPath = DefaultShaderAbsolutePath();
            if (std::filesystem::exists(shaderPath))
            {
                return true;
            }

            std::ofstream file(shaderPath, std::ios::trunc);
            if (!file)
            {
                return false;
            }

            file << DefaultPbrShaderTemplate();
            return static_cast<bool>(file);
        }

        void OpenCreateShaderPopup()
        {
            std::snprintf(createShaderName_.data(), createShaderName_.size(), "%s", "NewShader");
            createShaderPopupQueued_ = true;
        }

        void OpenCreateFolderPopup()
        {
            std::snprintf(createFolderName_.data(), createFolderName_.size(), "%s", "New Folder");
            createFolderPopupQueued_ = true;
        }

        std::filesystem::path CurrentContentFolderPath() const
        {
            if (!currentProject_.IsValid())
            {
                return {};
            }

            if (contentFolder_.empty())
            {
                return currentProject_.ContentPath();
            }

            return (currentProject_.ContentPath() / std::filesystem::path(contentFolder_)).lexically_normal();
        }

        void SetContentFolder(std::string folder)
        {
            std::filesystem::path relativeFolder = std::filesystem::path(folder).lexically_normal();
            if (relativeFolder.is_absolute())
            {
                relativeFolder.clear();
            }
            std::string normalizedFolder = relativeFolder.generic_string();
            if (normalizedFolder == "." || normalizedFolder.rfind("../", 0) == 0 || normalizedFolder == "..")
            {
                normalizedFolder.clear();
            }

            contentFolder_ = normalizedFolder;
            selectedContentItem_ = 0;
            contentSearch_[0] = '\0';
            MarkProjectDirty();
        }

        bool CreateContentFolder(const std::string& folderName)
        {
            if (!currentProject_.IsValid())
            {
                MessageBoxA(hwnd_, "Open a project before creating folders.", "Create Folder", MB_OK | MB_ICONWARNING);
                return false;
            }

            const std::string sanitizedName = SanitizeAssetName(folderName, "New Folder");
            std::error_code ec;
            std::filesystem::create_directories(currentProject_.ContentPath(), ec);
            if (ec)
            {
                MessageBoxA(hwnd_, "Failed to create the Content folder.", "Create Folder", MB_OK | MB_ICONERROR);
                return false;
            }

            const std::filesystem::path parentFolder = CurrentContentFolderPath();
            std::filesystem::create_directories(parentFolder, ec);
            if (ec)
            {
                MessageBoxA(hwnd_, "Failed to create the current folder.", "Create Folder", MB_OK | MB_ICONERROR);
                return false;
            }

            const std::filesystem::path folderPath = MakeUniquePath(parentFolder, sanitizedName);
            std::filesystem::create_directories(folderPath, ec);
            if (ec)
            {
                MessageBoxA(hwnd_, "Failed to create the folder.", "Create Folder", MB_OK | MB_ICONERROR);
                return false;
            }

            assetDatabase_.Refresh();
            contentDrawerOpen_ = true;
            contentFolder_ = folderPath.lexically_relative(currentProject_.ContentPath()).generic_string();
            contentSearch_[0] = '\0';
            saveStatusMessage_ = "Created folder";
            saveStatusTimer_ = 2.0f;
            MarkProjectDirty();
            return true;
        }

        void DrawCreateFolderPopup()
        {
            if (createFolderPopupQueued_)
            {
                ImGui::OpenPopup("##CreateFolderPopup");
                createFolderPopupQueued_ = false;
            }

            if (!ImGui::BeginPopup("##CreateFolderPopup"))
            {
                return;
            }

            ImGui::TextDisabled("Create Folder");
            ImGui::Separator();
            ImGui::TextWrapped("This creates a folder under the current project's Content root.");
            ImGui::Spacing();
            ImGui::SetNextItemWidth(260.0f);
            ImGui::InputText("Name", createFolderName_.data(), createFolderName_.size());
            ImGui::Spacing();
            if (ImGui::Button("Create", ImVec2(120.0f, 0.0f)))
            {
                if (CreateContentFolder(createFolderName_.data()))
                {
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(120.0f, 0.0f)))
            {
                ImGui::CloseCurrentPopup();
            }

            ImGui::EndPopup();
        }

        void DrawCreateShaderPopup()
        {
            if (createShaderPopupQueued_)
            {
                ImGui::OpenPopup("##CreateShaderPopup");
                createShaderPopupQueued_ = false;
            }

            if (!ImGui::BeginPopup("##CreateShaderPopup"))
            {
                return;
            }

            ImGui::TextDisabled("Create HLSL Material Shader");
            ImGui::Separator();
            ImGui::TextWrapped("This writes a new .hlsl file under Content/Shaders. After creation, pick it from a mesh's Shader dropdown.");
            ImGui::Spacing();
            ImGui::SetNextItemWidth(260.0f);
            ImGui::InputText("Name", createShaderName_.data(), createShaderName_.size());
            ImGui::Spacing();
            if (ImGui::Button("Create", ImVec2(120.0f, 0.0f)))
            {
                CreateShaderAsset(createShaderName_.data());
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(120.0f, 0.0f)))
            {
                ImGui::CloseCurrentPopup();
            }

            ImGui::EndPopup();
        }

        bool DrawShaderPathSelector(std::string& shaderPath, const char* label, const char* comboId, bool recordSceneUndo)
        {
            bool changed = false;
            const std::string engineDefaultPreview = std::string("Engine Default (") + DefaultShaderRelativePath() + ")";
            const char* preview = shaderPath.empty() ? engineDefaultPreview.c_str() : shaderPath.c_str();

            ImGui::TextUnformatted(label);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo(comboId, preview))
            {
                ImGui::TextDisabled("Search and select a material shader from the current project's Content folder.");
                ImGui::SetNextItemWidth(-FLT_MIN);
                const std::string searchId = std::string(comboId) + "Search";
                ImGui::InputTextWithHint(searchId.c_str(), "Search material shaders", shaderSearch_.data(), shaderSearch_.size());
                ImGui::Separator();

                std::vector<std::pair<std::string, std::string>> shaderAssets;
                const std::string queryLower = ToLowerAsciiCopy(shaderSearch_.data());
                auto addShaderAsset = [&](const std::string& relativePath, const std::string& fileName)
                    {
                        const auto duplicate = std::find_if(shaderAssets.begin(), shaderAssets.end(), [&](const auto& item)
                            {
                                return item.first == relativePath;
                            });
                        if (duplicate == shaderAssets.end())
                        {
                            shaderAssets.emplace_back(relativePath, fileName);
                        }
                    };

                assetDatabase_.VisitEntries([&](const Neo::Core::AssetRecord& asset, std::size_t)
                    {
                        if (asset.type != "Shader")
                        {
                            return;
                        }

                        if (!queryLower.empty() && asset.searchKeyLower.find(queryLower) == std::string::npos)
                        {
                            return;
                        }

                        addShaderAsset(asset.relativePath, asset.fileName);
                    });

                const std::string defaultShaderPath = DefaultShaderRelativePath();
                const std::string defaultShaderSearchKey = ToLowerAsciiCopy(defaultShaderPath + " DefaultPbr.hlsl");
                if ((queryLower.empty() || defaultShaderSearchKey.find(queryLower) != std::string::npos)
                    && currentProject_.IsValid()
                    && std::filesystem::exists(DefaultShaderAbsolutePath()))
                {
                    addShaderAsset(defaultShaderPath, "DefaultPbr.hlsl");
                }

                if (shaderAssets.empty())
                {
                    ImGui::TextDisabled("No material shader assets found.");
                    ImGui::TextWrapped("Use the Content Drawer to create a shader first.");
                }
                else
                {
                    if (ImGui::Selectable(engineDefaultPreview.c_str(), shaderPath.empty()))
                    {
                        if (recordSceneUndo)
                        {
                            BeginSceneEditTransaction();
                        }
                        shaderPath.clear();
                        MarkProjectDirty();
                        changed = true;
                    }

                    for (const auto& shaderAsset : shaderAssets)
                    {
                        const std::string& assetShaderPath = shaderAsset.first;
                        const std::string& shaderFileName = shaderAsset.second;
                        const bool selected = shaderPath == assetShaderPath;
                        std::string itemLabel = shaderFileName;
                        if (assetShaderPath != shaderFileName)
                        {
                            itemLabel += "  [";
                            itemLabel += assetShaderPath;
                            itemLabel += "]";
                        }

                        if (ImGui::Selectable(itemLabel.c_str(), selected))
                        {
                            if (recordSceneUndo)
                            {
                                BeginSceneEditTransaction();
                            }
                            shaderPath = assetShaderPath;
                            MarkProjectDirty();
                            changed = true;
                        }
                    }
                }

                ImGui::EndCombo();
            }

            if (ImGui::Button("Create Material Shader"))
            {
                OpenCreateShaderPopup();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("Stored under Content/Shaders.");
            DrawCreateShaderPopup();
            return changed;
        }

        bool DrawMaterialShaderSelector(SceneNodeState& node)
        {
            return DrawShaderPathSelector(node.material.shaderPath, "Material Shader", "##MaterialShader", true);
        }

        const char* TextureSemanticLabel(TextureSemantic semantic) const
        {
            switch (semantic)
            {
            case TextureSemantic::BaseColor:
                return "Base Color Texture";
            case TextureSemantic::Normal:
                return "Normal Texture";
            case TextureSemantic::Metallic:
                return "Metallic Texture";
            case TextureSemantic::Roughness:
                return "Roughness Texture";
            case TextureSemantic::Specular:
            default:
                return "Specular Texture";
            }
        }

        std::string& EditableMaterialTexturePath(MaterialState& material, TextureSemantic semantic) const
        {
            switch (semantic)
            {
            case TextureSemantic::BaseColor:
                return material.baseColorTexture;
            case TextureSemantic::Normal:
                return material.normalTexture;
            case TextureSemantic::Metallic:
                return material.metallicTexture;
            case TextureSemantic::Roughness:
                return material.roughnessTexture;
            case TextureSemantic::Specular:
            default:
                return material.specularTexture;
            }
        }

        bool DrawMaterialTextureSelector(SceneNodeState& node, TextureSemantic semantic)
        {
            bool changed = false;
            std::string& selectedTexture = EditableMaterialTexturePath(node.material, semantic);
            const char* label = TextureSemanticLabel(semantic);
            const char* preview = selectedTexture.empty() ? "<auto>" : selectedTexture.c_str();

            ImGui::TextUnformatted(label);
            ImGui::SetNextItemWidth(-1.0f);
            std::string comboId = std::string("##") + label;
            if (ImGui::BeginCombo(comboId.c_str(), preview))
            {
                ImGui::TextDisabled("Pick any texture from this project's Content folder. <auto> uses shader-folder or imported mesh defaults.");
                ImGui::Separator();
                if (ImGui::Selectable("<auto>", selectedTexture.empty()))
                {
                    BeginSceneEditTransaction();
                    selectedTexture.clear();
                    MarkProjectDirty();
                    changed = true;
                }

                std::vector<std::pair<std::string, std::string>> textureAssets;
                assetDatabase_.VisitEntries([&](const Neo::Core::AssetRecord& asset, std::size_t)
                    {
                        if (asset.type != "Texture")
                        {
                            return;
                        }

                        textureAssets.emplace_back(asset.relativePath, asset.fileName);
                    });

                std::sort(textureAssets.begin(), textureAssets.end(), [](const auto& left, const auto& right)
                    {
                        return ToLowerAsciiCopy(left.first) < ToLowerAsciiCopy(right.first);
                    });

                for (const auto& textureAsset : textureAssets)
                {
                    const std::string& texturePath = textureAsset.first;
                    const bool selected = selectedTexture == texturePath;
                    std::string itemLabel = textureAsset.second;
                    if (texturePath != textureAsset.second)
                    {
                        itemLabel += "  [";
                        itemLabel += texturePath;
                        itemLabel += "]";
                    }

                    if (ImGui::Selectable(itemLabel.c_str(), selected))
                    {
                        BeginSceneEditTransaction();
                        selectedTexture = texturePath;
                        QueueTextureCompression((currentProject_.ContentPath() / std::filesystem::path(selectedTexture)).lexically_normal());
                        MarkProjectDirty();
                        changed = true;
                    }
                    if (selected)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }

                ImGui::EndCombo();
            }

            return changed;
        }

        void DrawHlslMaterialTextureSlot(TextureSemantic semantic) const
        {
            const char* label = TextureSemanticLabel(semantic);
            char value[] = "HLSL";

            ImGui::TextUnformatted(label);
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::BeginDisabled();
            const std::string inputId = std::string("##") + label + "HLSL";
            ImGui::InputText(inputId.c_str(), value, static_cast<std::size_t>(std::size(value)), ImGuiInputTextFlags_ReadOnly);
            ImGui::EndDisabled();
        }

        bool DrawMaterialControls(SceneNodeState& node)
        {
            bool changed = false;
            ImGui::Spacing();
            ImGui::TextDisabled("Material");
            ImGui::Separator();
            changed = DrawMaterialShaderSelector(node) || changed;
            ImGui::Spacing();
            ImGui::TextDisabled("Texture Bindings");
            if (!node.material.shaderPath.empty())
            {
                DrawHlslMaterialTextureSlot(TextureSemantic::BaseColor);
                DrawHlslMaterialTextureSlot(TextureSemantic::Normal);
                DrawHlslMaterialTextureSlot(TextureSemantic::Metallic);
                DrawHlslMaterialTextureSlot(TextureSemantic::Roughness);
                DrawHlslMaterialTextureSlot(TextureSemantic::Specular);
            }
            else
            {
                changed = DrawMaterialTextureSelector(node, TextureSemantic::BaseColor) || changed;
                changed = DrawMaterialTextureSelector(node, TextureSemantic::Normal) || changed;
                changed = DrawMaterialTextureSelector(node, TextureSemantic::Metallic) || changed;
                changed = DrawMaterialTextureSelector(node, TextureSemantic::Roughness) || changed;
                changed = DrawMaterialTextureSelector(node, TextureSemantic::Specular) || changed;
            }

            return changed;
        }

        void ApplyPhysicsInspectorChange(int nodeIndex, bool rebuildBodies)
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                if (rebuildBodies)
                {
                    EnsureMeshCollisionSettingsLoadedForScene();
                    physics_.RebuildSceneBodies(sceneNodes_, currentProject_.ContentPath(), meshCollisionSettings_);
                }
                else if (IsValidSceneNodeIndex(nodeIndex))
                {
                    const SceneNodeState& node = sceneNodes_[static_cast<std::size_t>(nodeIndex)];
                    physics_.ApplySceneBodyPhysics(nodeIndex, node.physics);
                }
            }
            else
            {
                BeginSceneEditTransaction();
            }

            MarkProjectDirty();
        }

        bool DrawInspectorInputFloat(const char* label, const char* id, float* value, float step, float fastStep, const char* format)
        {
            ImGui::TextUnformatted(label);
            ImGui::SetNextItemWidth(-1.0f);
            return ImGui::InputFloat(id, value, step, fastStep, format);
        }

        bool DrawInspectorInputFloat3(const char* label, const char* id, float* values, const char* format)
        {
            ImGui::TextUnformatted(label);
            ImGui::SetNextItemWidth(-1.0f);
            return ImGui::InputFloat3(id, values, format);
        }

        bool DrawInspectorColor3(const char* label, const char* id, float* values)
        {
            ImGui::TextUnformatted(label);
            ImGui::SetNextItemWidth(-1.0f);
            return ImGui::ColorEdit3(id, values);
        }

        bool DrawMobilityPhysicsControls(SceneNodeState& node, int nodeIndex)
        {
            if (!IsPhysicsConfigurableNodeKind(node.kind))
            {
                return false;
            }

            bool changed = false;
            ImGui::Spacing();
            ImGui::TextDisabled("Mobility");
            ImGui::Separator();
            ImGui::BeginDisabled(viewportMode_ == ViewportMode::Play);
            if (ImGui::BeginCombo("##Mobility", NodeMobilityLabel(node.mobility)))
            {
                for (int option = 0; option < 2; ++option)
                {
                    const NodeMobility mobility = static_cast<NodeMobility>(option);
                    const bool selected = node.mobility == mobility;
                    if (ImGui::Selectable(NodeMobilityLabel(mobility), selected))
                    {
                        if (!selected)
                        {
                            ApplyPhysicsInspectorChange(nodeIndex, true);
                            node.mobility = mobility;
                            changed = true;
                        }
                    }
                    if (selected)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            ImGui::Spacing();
            ImGui::TextDisabled("Physics");
            ImGui::Separator();
            if (ImGui::Checkbox("Simulate Physics", &node.physics.simulate))
            {
                ApplyPhysicsInspectorChange(nodeIndex, true);
                changed = true;
            }

            ImGui::BeginDisabled(!node.physics.simulate);
            if (DrawInspectorInputFloat("Mass", "##PhysicsMass", &node.physics.mass, 0.05f, 1.0f, "%.3f"))
            {
                ApplyPhysicsInspectorChange(nodeIndex, false);
                changed = true;
            }
            if (DrawInspectorInputFloat("Friction", "##PhysicsFriction", &node.physics.friction, 0.05f, 1.0f, "%.3f"))
            {
                ApplyPhysicsInspectorChange(nodeIndex, false);
                changed = true;
            }
            if (DrawInspectorInputFloat("Restitution", "##PhysicsRestitution", &node.physics.restitution, 0.05f, 1.0f, "%.3f"))
            {
                ApplyPhysicsInspectorChange(nodeIndex, false);
                changed = true;
            }
            if (DrawInspectorInputFloat("Linear Damping", "##PhysicsLinearDamping", &node.physics.linearDamping, 0.005f, 0.1f, "%.3f"))
            {
                ApplyPhysicsInspectorChange(nodeIndex, false);
                changed = true;
            }
            if (DrawInspectorInputFloat("Angular Damping", "##PhysicsAngularDamping", &node.physics.angularDamping, 0.005f, 0.1f, "%.3f"))
            {
                ApplyPhysicsInspectorChange(nodeIndex, false);
                changed = true;
            }
            ImGui::EndDisabled();
            ImGui::EndDisabled();

            return changed;
        }

        bool CreateShaderAsset(const std::string& shaderName)
        {
            if (!currentProject_.IsValid() || shaderName.empty())
            {
                return false;
            }

            std::string sanitizedName = shaderName;
            for (char& ch : sanitizedName)
            {
                if (!(std::isalnum(static_cast<unsigned char>(ch)) != 0 || ch == '_' || ch == '-'))
                {
                    ch = '_';
                }
            }

            std::error_code ec;
            const std::filesystem::path shaderDirectory = currentProject_.ContentPath() / "Shaders";
            std::filesystem::create_directories(shaderDirectory, ec);
            if (ec)
            {
                return false;
            }

            const std::filesystem::path fileName = sanitizedName + ".hlsl";
            const std::filesystem::path shaderPath = MakeUniquePath(shaderDirectory, fileName);
            std::ofstream file(shaderPath, std::ios::trunc);
            if (!file)
            {
                return false;
            }

            file << DefaultPbrShaderTemplate();
            const bool success = static_cast<bool>(file);
            if (success)
            {
                assetDatabase_.Refresh();
                contentDrawerOpen_ = true;
                contentFolder_ = "Shaders";
                std::snprintf(contentSearch_.data(), contentSearch_.size(), "%s", sanitizedName.c_str());
                std::snprintf(shaderSearch_.data(), shaderSearch_.size(), "%s", sanitizedName.c_str());
                saveStatusMessage_ = "Created shader";
                saveStatusTimer_ = 2.0f;
                MarkProjectDirty();
            }
            return success;
        }

        void QueueTextureCompression(const std::filesystem::path& texturePath)
        {
            if (!IsSourceTextureAssetPath(texturePath))
            {
                return;
            }

            const std::filesystem::path optimizedPath = OptimizedTexturePathForSource(texturePath);
            std::error_code ec;
            if (std::filesystem::exists(optimizedPath, ec) && !ec)
            {
                const std::filesystem::file_time_type sourceWriteTime = std::filesystem::last_write_time(texturePath, ec);
                if (ec)
                {
                    ec.clear();
                }
                const std::filesystem::file_time_type optimizedWriteTime = std::filesystem::last_write_time(optimizedPath, ec);
                if (ec)
                {
                    ec.clear();
                }

                UINT ddsWidth = 0;
                UINT ddsHeight = 0;
                UINT ddsMipCount = 0;
                const bool hasValidMipChain = ReadDdsDxt1Header(optimizedPath, ddsWidth, ddsHeight, ddsMipCount)
                    && ddsMipCount >= ExpectedMipCount(ddsWidth, ddsHeight);
                if (hasValidMipChain && optimizedWriteTime >= sourceWriteTime)
                {
                    return;
                }
            }

            if (!textureCompressionActive_ && textureCompressionQueue_.empty())
            {
                textureCompressionCompleted_ = 0;
                textureCompressionTotal_ = 0;
            }

            const std::filesystem::path normalizedPath = texturePath.lexically_normal();
            const auto duplicate = std::find(textureCompressionQueue_.begin(), textureCompressionQueue_.end(), normalizedPath);
            if (duplicate != textureCompressionQueue_.end())
            {
                return;
            }

            textureCompressionQueue_.push_back(normalizedPath);
            textureCompressionTotal_ = textureCompressionCompleted_ + textureCompressionQueue_.size();
            textureCompressionActive_ = true;
            textureCompressionError_.clear();
        }

        void QueueExistingProjectTexturesForCompression()
        {
            if (!currentProject_.IsValid())
            {
                return;
            }

            std::error_code ec;
            const std::filesystem::path contentRoot = currentProject_.ContentPath();
            if (!std::filesystem::exists(contentRoot, ec) || !std::filesystem::is_directory(contentRoot, ec))
            {
                return;
            }

            for (std::filesystem::recursive_directory_iterator it(contentRoot, std::filesystem::directory_options::skip_permission_denied, ec), end;
                it != end && !ec;
                it.increment(ec))
            {
                const std::filesystem::directory_entry& entry = *it;
                if (!entry.is_regular_file(ec) || ec)
                {
                    ec.clear();
                    continue;
                }

                QueueTextureCompression(entry.path());
            }
        }

        void ProcessTextureCompressionQueue()
        {
            if (textureCompressionQueue_.empty())
            {
                if (textureCompressionActive_)
                {
                    textureCompressionActive_ = false;
                    textureCompressionCurrent_.clear();
                    assetDatabase_.Refresh();
                    saveStatusMessage_ = textureCompressionError_.empty() ? "Texture compression complete" : textureCompressionError_;
                    saveStatusTimer_ = 3.0f;
                }
                return;
            }

            const std::filesystem::path sourcePath = textureCompressionQueue_.front();
            textureCompressionQueue_.erase(textureCompressionQueue_.begin());
            textureCompressionCurrent_ = sourcePath.filename().generic_string();
            std::filesystem::path optimizedPath;
            std::string errorMessage;
            if (!BuildDxt1Texture(sourcePath, optimizedPath, errorMessage))
            {
                textureCompressionError_ = errorMessage.empty() ? "Texture compression failed" : errorMessage;
            }
            else
            {
                renderer_.InvalidateTexture(optimizedPath);
            }
            ++textureCompressionCompleted_;

            if (textureCompressionQueue_.empty())
            {
                textureCompressionActive_ = false;
                textureCompressionCurrent_.clear();
                assetDatabase_.Refresh();
                saveStatusMessage_ = textureCompressionError_.empty() ? "Texture compression complete" : textureCompressionError_;
                saveStatusTimer_ = 3.0f;
            }
        }

        void QueueMeshNativeConversion(const std::filesystem::path& sourcePath)
        {
            if (!IsSourceMeshAssetPath(sourcePath))
            {
                return;
            }

            const std::filesystem::path nativePath = NativeMeshPathForSource(sourcePath).lexically_normal();
            std::error_code ec;
            const auto sourceWriteTime = std::filesystem::last_write_time(sourcePath, ec);
            const bool sourceTimeValid = !ec;
            if (!ec && std::filesystem::exists(nativePath, ec) && !ec)
            {
                const auto nativeWriteTime = std::filesystem::last_write_time(nativePath, ec);
                if (!ec
                    && nativeWriteTime >= sourceWriteTime
                    && Neo::Assets::IsOptimizedNativeModel(nativePath))
                {
                    return;
                }
            }
            else if (!sourceTimeValid)
            {
                ec.clear();
            }

            if (!meshConversionActive_ && meshConversionQueue_.empty())
            {
                meshConversionCompleted_ = 0;
                meshConversionTotal_ = 0;
            }

            const std::filesystem::path normalizedPath = sourcePath.lexically_normal();
            const auto duplicate = std::find(meshConversionQueue_.begin(), meshConversionQueue_.end(), normalizedPath);
            if (duplicate != meshConversionQueue_.end())
            {
                return;
            }

            meshConversionQueue_.push_back(normalizedPath);
            meshConversionTotal_ = meshConversionCompleted_ + meshConversionQueue_.size();
            meshConversionActive_ = true;
            meshConversionError_.clear();
        }

        void QueueExistingProjectMeshesForConversion()
        {
            if (!currentProject_.IsValid())
            {
                return;
            }

            std::error_code ec;
            const std::filesystem::path contentRoot = currentProject_.ContentPath();
            if (!std::filesystem::exists(contentRoot, ec) || !std::filesystem::is_directory(contentRoot, ec))
            {
                return;
            }

            for (std::filesystem::recursive_directory_iterator it(contentRoot, std::filesystem::directory_options::skip_permission_denied, ec), end;
                it != end && !ec;
                it.increment(ec))
            {
                const std::filesystem::directory_entry& entry = *it;
                if (!entry.is_regular_file(ec) || ec)
                {
                    ec.clear();
                    continue;
                }

                QueueMeshNativeConversion(entry.path());
            }
        }

        void ProcessMeshConversionQueue()
        {
            if (meshConversionQueue_.empty())
            {
                if (meshConversionActive_)
                {
                    meshConversionActive_ = false;
                    meshConversionCurrent_.clear();
                    assetDatabase_.Refresh();
                    saveStatusMessage_ = meshConversionError_.empty() ? "Mesh conversion complete" : meshConversionError_;
                    saveStatusTimer_ = 3.0f;
                }
                return;
            }

            const std::filesystem::path sourcePath = meshConversionQueue_.front();
            meshConversionQueue_.erase(meshConversionQueue_.begin());
            meshConversionCurrent_ = sourcePath.filename().generic_string();

            const std::filesystem::path nativePath = NativeMeshPathForSource(sourcePath).lexically_normal();
            std::string errorMessage;
            if (!Neo::Assets::ConvertToNativeModel(sourcePath, nativePath, errorMessage))
            {
                meshConversionError_ = errorMessage.empty() ? "Mesh conversion failed" : errorMessage;
            }
            else
            {
                renderer_.InvalidateMesh(sourcePath);
                renderer_.InvalidateMesh(nativePath);
            }

            ++meshConversionCompleted_;
            if (meshConversionQueue_.empty())
            {
                meshConversionActive_ = false;
                meshConversionCurrent_.clear();
                assetDatabase_.Refresh();
                saveStatusMessage_ = meshConversionError_.empty() ? "Mesh conversion complete" : meshConversionError_;
                saveStatusTimer_ = 3.0f;
            }
        }

        bool ExportAssetToFolder(const Neo::Core::AssetRecord& asset)
        {
            if (asset.path.empty() || !std::filesystem::is_regular_file(asset.path))
            {
                MessageBoxA(hwnd_, "The selected asset file is missing.", "Export Asset", MB_OK | MB_ICONWARNING);
                return false;
            }

            std::filesystem::path destinationFolder;
            if (!PickFolderDialog(hwnd_, destinationFolder))
            {
                return false;
            }

            std::error_code ec;
            std::filesystem::create_directories(destinationFolder, ec);
            if (ec)
            {
                MessageBoxA(hwnd_, "Failed to open the export destination.", "Export Asset", MB_OK | MB_ICONERROR);
                return false;
            }

            const std::filesystem::path destination = MakeUniquePath(destinationFolder, asset.path.filename());
            std::filesystem::copy_file(asset.path, destination, std::filesystem::copy_options::overwrite_existing, ec);
            if (ec)
            {
                MessageBoxA(hwnd_, "Failed to export the selected asset.", "Export Asset", MB_OK | MB_ICONERROR);
                return false;
            }

            saveStatusMessage_ = "Exported asset";
            saveStatusTimer_ = 2.0f;
            return true;
        }

        bool ImportFilesIntoProject()
        {
            if (!currentProject_.IsValid())
            {
                MessageBoxA(hwnd_, "Open a project before importing files.", "Import Files", MB_OK | MB_ICONWARNING);
                return false;
            }

            std::vector<std::filesystem::path> sourceFiles;
            if (!PickFilesDialog(hwnd_, sourceFiles))
            {
                return false;
            }

            std::error_code ec;
            const std::filesystem::path importDirectory = CurrentContentFolderPath();
            std::filesystem::create_directories(importDirectory, ec);
            if (ec)
            {
                MessageBoxA(hwnd_, "Failed to create the current Content folder.", "Import Files", MB_OK | MB_ICONERROR);
                return false;
            }

            std::size_t importedCount = 0;
            for (const std::filesystem::path& sourcePath : sourceFiles)
            {
                if (!std::filesystem::is_regular_file(sourcePath))
                {
                    continue;
                }

                const std::filesystem::path destination = MakeUniquePath(importDirectory, sourcePath.filename());
                std::filesystem::copy_file(sourcePath, destination, std::filesystem::copy_options::overwrite_existing, ec);
                if (!ec)
                {
                    ++importedCount;
                    QueueTextureCompression(destination);

                    if (IsSourceMeshAssetPath(sourcePath))
                    {
                        QueueMeshNativeConversion(destination);

                        std::string dependencyError;
                        const std::vector<std::filesystem::path> dependencies = Neo::Assets::CollectReferencedTexturePaths(sourcePath, dependencyError);
                        for (const std::filesystem::path& dependencyPath : dependencies)
                        {
                            if (!std::filesystem::is_regular_file(dependencyPath))
                            {
                                continue;
                            }

                            const std::filesystem::path dependencyDestination = MakeUniquePath(importDirectory, dependencyPath.filename());
                            std::error_code dependencyEc;
                            std::filesystem::copy_file(dependencyPath, dependencyDestination, std::filesystem::copy_options::overwrite_existing, dependencyEc);
                            if (!dependencyEc)
                            {
                                ++importedCount;
                                QueueTextureCompression(dependencyDestination);
                            }
                        }
                    }
                }
            }

            if (importedCount == 0)
            {
                saveStatusMessage_ = "No files imported";
                saveStatusTimer_ = 2.0f;
                return false;
            }

            assetDatabase_.Refresh();
            MarkProjectDirty();
            saveStatusMessage_ = "Imported files";
            saveStatusTimer_ = 2.0f;
            return true;
        }

        bool DeleteProjectFromLauncher(const std::filesystem::path& projectPath)
        {
            if (projectPath.empty())
            {
                return false;
            }

            const std::string projectLabel = projectPath.filename().generic_string();
            const std::string message = "Delete project " + projectLabel + "?\n\nThis will remove the project folder from disk.";

            const int response = MessageBoxA(hwnd_, message.c_str(), "Delete Project", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
            if (response != IDYES)
            {
                return false;
            }

            std::error_code ec;
            const std::uintmax_t removedCount = std::filesystem::remove_all(projectPath, ec);
            if (ec)
            {
                const std::string errorText = "Failed to delete project folder:\n" + projectPath.generic_string();
                MessageBoxA(hwnd_, errorText.c_str(), "Delete Project Failed", MB_OK | MB_ICONERROR);
                return false;
            }

            recentProjects_.erase(std::remove(recentProjects_.begin(), recentProjects_.end(), projectPath), recentProjects_.end());
            SaveRecentProjects();

            if (currentProject_.IsValid() && currentProject_.RootPath() == projectPath)
            {
                currentProject_ = Neo::Core::Project{};
                projectDirty_ = false;
                saveStatusMessage_.clear();
                mode_ = AppMode::Launcher;
            }

            UpdateWindowTitle();
            (void)removedCount;
            return true;
        }

        bool BrowseForFolderDialog(std::filesystem::path& outPath)
        {
            return PickFolderDialog(hwnd_, outPath);
        }

        std::filesystem::path ResolveAssetRoot() const
        {
            const std::filesystem::path contentRoot("Content");
            if (std::filesystem::exists(contentRoot))
            {
                return contentRoot;
            }

            const std::filesystem::path demoRoot("third_party/JoltPhysics/Assets");
            if (std::filesystem::exists(demoRoot))
            {
                return demoRoot;
            }

            return contentRoot;
        }

        void BuildUi(float deltaSeconds)
        {
            ImGuizmo::BeginFrame();

            if (saveStatusTimer_ > 0.0f)
            {
                saveStatusTimer_ = std::max(0.0f, saveStatusTimer_ - deltaSeconds);
            }

            if (mode_ == AppMode::Launcher)
            {
                DrawLauncherWindow(deltaSeconds);
                return;
            }

            if (mode_ == AppMode::Loading)
            {
                UpdateProjectLoading(deltaSeconds);
                DrawProjectLoadingScreen();
                return;
            }

            SyncRuntimeSceneNodes();
            ProcessMeshConversionQueue();
            ProcessTextureCompressionQueue();

            HandleEditorShortcuts();
            const float drawerOpenTarget = contentDrawerOpen_ ? 1.0f : 0.0f;
            const float drawerLerpAmount = std::clamp(deltaSeconds * 14.0f, 0.0f, 1.0f);
            contentDrawerAnimation_ += (drawerOpenTarget - contentDrawerAnimation_) * drawerLerpAmount;

            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            const ImVec2 rootPos = viewport->WorkPos;
            const ImVec2 rootSize = viewport->WorkSize;

            const float drawerTargetHeight = contentDrawerOpen_ ? 320.0f : 28.0f;
            const float drawerHeight = 28.0f + (drawerTargetHeight - 28.0f) * contentDrawerAnimation_;
            const float contentHeight = std::max(rootSize.y - drawerHeight, 200.0f);

            BeginEditorDockHost(rootPos, ImVec2(rootSize.x, contentHeight), viewport->ID);
            DrawViewportWindow(deltaSeconds);
            DrawStaticMeshEditorWindow(deltaSeconds);
            if (mode_ == AppMode::Launcher)
            {
                return;
            }
            DrawInspectorWindow();
            DrawOutlinerWindow();

            DrawContentDrawer(ImVec2(rootPos.x, rootPos.y + contentHeight), ImVec2(rootSize.x, drawerHeight));
            DrawTextureCompressionOverlay();
            DrawMeshConversionOverlay();
            EndSceneEditTransactionIfIdle();
            EndStaticMeshEditorEditTransactionIfIdle();

            if (showDemoWindow_)
            {
                ImGui::ShowDemoWindow(&showDemoWindow_);
            }
        }

        void HandleEditorShortcuts()
        {
            const ImGuiIO& io = ImGui::GetIO();
            const bool ctrlDown = IsCtrlModifierDown();
            if (ctrlDown && ImGui::IsKeyPressed(ImGuiKey_Space, false))
            {
                contentDrawerOpen_ = !contentDrawerOpen_;
                MarkProjectDirty();
            }

            if (ctrlDown && ImGui::IsKeyPressed(ImGuiKey_S, false))
            {
                SaveAll();
            }

            if (ctrlDown && ImGui::IsKeyPressed(ImGuiKey_Z, false))
            {
                UndoMostRecentEditorChange();
            }

            if (!io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
            {
                DeleteSelectedSceneNodes();
            }
        }

        void DrawLauncherWindow(float deltaSeconds)
        {
            (void)deltaSeconds;

            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(viewport->WorkPos);
            ImGui::SetNextWindowSize(viewport->WorkSize);

            constexpr ImGuiWindowFlags launcherFlags =
                ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoBringToFrontOnFocus |
                ImGuiWindowFlags_NoNavFocus;

            ImGui::Begin("##LauncherRoot", nullptr, launcherFlags);
            const ImVec2 launcherSize = ImGui::GetContentRegionAvail();
            const float sidebarWidth = 240.0f;

            ImGui::BeginChild("##LauncherSidebar", ImVec2(sidebarWidth, 0.0f), true);
            ImGui::TextDisabled("Neo Engine");
            ImGui::Separator();
            if (ImGui::Selectable("Projects", launcherSection_ == LauncherSection::Projects))
            {
                launcherSection_ = LauncherSection::Projects;
            }
            if (ImGui::Selectable("Create Project", launcherSection_ == LauncherSection::CreateProject))
            {
                launcherSection_ = LauncherSection::CreateProject;
            }
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextDisabled("Workflow");
            ImGui::TextWrapped("Open recent projects or create a new one from the same launcher.");
            ImGui::EndChild();

            ImGui::SameLine();

            ImGui::BeginChild("##LauncherMain", ImVec2(launcherSize.x - sidebarWidth - 8.0f, 0.0f), true);
            ImGui::TextDisabled("Launcher");
            ImGui::SameLine();
            ImGui::TextWrapped("| Create, open, and manage projects");
            ImGui::Separator();

            if (launcherSection_ == LauncherSection::Projects)
            {
                ImGui::TextDisabled("Projects");
                ImGui::TextWrapped("Open a project from the recent list or browse to a project folder on disk.");
                ImGui::Spacing();

                if (ImGui::Button("Browse Project Folder"))
                {
                    std::filesystem::path picked;
                    if (BrowseForFolderDialog(picked))
                    {
                        std::string pickedText = picked.generic_string();
                        std::snprintf(openProjectPath_.data(), openProjectPath_.size(), "%s", pickedText.c_str());
                        OpenProjectFromLauncher(picked);
                    }
                }

                ImGui::Spacing();
                if (recentProjects_.empty())
                {
                    ImGui::TextDisabled("No recent projects yet.");
                }
                else
                {
                    if (ImGui::BeginTable("##RecentProjectsTable", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp))
                    {
                        ImGui::TableSetupColumn("Project");
                        ImGui::TableSetupColumn("Open", ImGuiTableColumnFlags_WidthFixed, 90.0f);
                        ImGui::TableSetupColumn("Delete", ImGuiTableColumnFlags_WidthFixed, 90.0f);
                        ImGui::TableHeadersRow();

                        for (const std::filesystem::path& projectPath : recentProjects_)
                        {
                            const std::string label = projectPath.generic_string();
                            ImGui::PushID(label.c_str());
                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0);
                            if (ImGui::Selectable(label.c_str(), false))
                            {
                                OpenProjectFromLauncher(projectPath);
                            }
                            if (ImGui::IsItemHovered())
                            {
                                ImGui::SetTooltip("%s", label.c_str());
                            }

                            ImGui::TableSetColumnIndex(1);
                            if (ImGui::SmallButton("Open"))
                            {
                                OpenProjectFromLauncher(projectPath);
                            }

                            ImGui::TableSetColumnIndex(2);
                            if (ImGui::SmallButton("Delete"))
                            {
                                DeleteProjectFromLauncher(projectPath);
                            }
                            ImGui::PopID();
                        }

                        ImGui::EndTable();
                    }
                }
            }
            else
            {
                ImGui::TextDisabled("Create Project");
                ImGui::TextWrapped("Choose a project name and a folder. The project will be created inside that folder.");
                ImGui::Spacing();
                ImGui::InputText("Project Name", launcherProjectName_.data(), launcherProjectName_.size());
                ImGui::InputText("Project Folder", launcherProjectLocation_.data(), launcherProjectLocation_.size());
                if (ImGui::Button("Browse Location"))
                {
                    std::filesystem::path picked;
                    if (BrowseForFolderDialog(picked))
                    {
                        std::string pickedText = picked.generic_string();
                        std::snprintf(launcherProjectLocation_.data(), launcherProjectLocation_.size(), "%s", pickedText.c_str());
                    }
                }

                ImGui::Spacing();
                if (ImGui::Button("Create Project", ImVec2(-FLT_MIN, 36.0f)))
                {
                    CreateProjectFromLauncher();
                }

                ImGui::Spacing();
                if (launcherProjectLocation_[0] == '\0')
                {
                    ImGui::TextDisabled("Project root: no folder selected yet.");
                    ImGui::TextDisabled("Project file: will be named after the project.");
                }
                else
                {
                    const std::filesystem::path projectRoot = std::filesystem::path(launcherProjectLocation_.data()) / launcherProjectName_.data();
                    const std::filesystem::path projectFile = projectRoot / (std::string(launcherProjectName_.data()) + ".neo-project");
                    ImGui::TextDisabled("Project root:");
                    ImGui::TextWrapped("%s", projectRoot.generic_string().c_str());
                    ImGui::TextDisabled("Project file:");
                    ImGui::TextWrapped("%s", projectFile.generic_string().c_str());
                }
            }

            ImGui::EndChild();
            ImGui::End();
        }

        void DrawProjectLoadingScreen()
        {
            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(viewport->WorkPos);
            ImGui::SetNextWindowSize(viewport->WorkSize);

            constexpr ImGuiWindowFlags loadingFlags =
                ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoBringToFrontOnFocus |
                ImGuiWindowFlags_NoNavFocus;

            ImGui::Begin("##ProjectLoadingScreen", nullptr, loadingFlags);

            const ImVec2 available = ImGui::GetContentRegionAvail();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const ImVec2 panelSize(540.0f, 200.0f);
            const ImVec2 panelPos(
                origin.x + (available.x - panelSize.x) * 0.5f,
                origin.y + (available.y - panelSize.y) * 0.42f);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(
                viewport->WorkPos,
                ImVec2(viewport->WorkPos.x + viewport->WorkSize.x, viewport->WorkPos.y + viewport->WorkSize.y),
                IM_COL32(8, 11, 16, 255));

            drawList->AddRectFilled(panelPos, ImVec2(panelPos.x + panelSize.x, panelPos.y + panelSize.y), IM_COL32(12, 16, 22, 245), 14.0f);
            drawList->AddRect(panelPos, ImVec2(panelPos.x + panelSize.x, panelPos.y + panelSize.y), IM_COL32(82, 192, 230, 180), 14.0f, 0, 1.25f);

            drawList->AddText(ImVec2(panelPos.x + 24.0f, panelPos.y + 18.0f), IM_COL32(82, 192, 230, 255), "Loading Project");
            drawList->AddText(ImVec2(panelPos.x + 24.0f, panelPos.y + 46.0f), IM_COL32(226, 233, 239, 255), projectLoadMessage_.c_str());

            char percentText[32];
            std::snprintf(percentText, sizeof(percentText), "%.0f%%", projectLoadProgress_ * 100.0f);
            drawList->AddText(ImVec2(panelPos.x + panelSize.x - 84.0f, panelPos.y + 18.0f), IM_COL32(82, 192, 230, 255), percentText);

            ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 88.0f));
            ImGui::ProgressBar(projectLoadProgress_, ImVec2(panelSize.x - 48.0f, 24.0f));

            ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 126.0f));
            ImGui::TextDisabled("Current step: %s", projectLoadMessage_.c_str());
            ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 150.0f));
            if (projectLoadMessage_ == "Compiling shaders" && projectLoadShaderCompileCount_ > 0)
            {
                ImGui::TextDisabled("Warming %zu material shader%s for smooth viewport playback.",
                    projectLoadShaderCompileCount_,
                    projectLoadShaderCompileCount_ == 1 ? "" : "s");
            }
            else
            {
                ImGui::TextDisabled("Please wait while the editor prepares the project.");
            }

            ImGui::End();
        }

        void DrawTextureCompressionOverlay()
        {
            if (!textureCompressionActive_ && textureCompressionQueue_.empty())
            {
                return;
            }

            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(viewport->WorkPos);
            ImGui::SetNextWindowSize(viewport->WorkSize);

            constexpr ImGuiWindowFlags overlayFlags =
                ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoBringToFrontOnFocus |
                ImGuiWindowFlags_NoNavFocus |
                ImGuiWindowFlags_NoDocking;

            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.02f, 0.025f, 0.03f, 0.82f));
            ImGui::Begin("##TextureCompressionOverlay", nullptr, overlayFlags);
            ImGui::PopStyleColor();

            const ImVec2 available = ImGui::GetContentRegionAvail();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const ImVec2 panelSize(560.0f, 170.0f);
            const ImVec2 panelPos(
                origin.x + (available.x - panelSize.x) * 0.5f,
                origin.y + (available.y - panelSize.y) * 0.45f);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(panelPos, ImVec2(panelPos.x + panelSize.x, panelPos.y + panelSize.y), IM_COL32(12, 16, 22, 245), 14.0f);
            drawList->AddRect(panelPos, ImVec2(panelPos.x + panelSize.x, panelPos.y + panelSize.y), IM_COL32(82, 192, 230, 180), 14.0f, 0, 1.25f);
            drawList->AddText(ImVec2(panelPos.x + 24.0f, panelPos.y + 18.0f), IM_COL32(82, 192, 230, 255), "Compressing Textures");
            drawList->AddText(ImVec2(panelPos.x + 24.0f, panelPos.y + 46.0f), IM_COL32(226, 233, 239, 255), "Building GPU-native DXT assets for lower VRAM and faster sampling.");

            const float progress = textureCompressionTotal_ > 0
                ? std::clamp(static_cast<float>(textureCompressionCompleted_) / static_cast<float>(textureCompressionTotal_), 0.0f, 1.0f)
                : 0.0f;
            ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 84.0f));
            ImGui::ProgressBar(progress, ImVec2(panelSize.x - 48.0f, 24.0f));

            ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 122.0f));
            ImGui::TextDisabled("Processed %zu / %zu", textureCompressionCompleted_, textureCompressionTotal_);
            if (!textureCompressionCurrent_.empty())
            {
                ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 144.0f));
                ImGui::TextDisabled("Current: %s", textureCompressionCurrent_.c_str());
            }

            ImGui::End();
        }

        void DrawMeshConversionOverlay()
        {
            if (!meshConversionActive_ && meshConversionQueue_.empty())
            {
                return;
            }

            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(viewport->WorkPos);
            ImGui::SetNextWindowSize(viewport->WorkSize);

            constexpr ImGuiWindowFlags overlayFlags =
                ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoBringToFrontOnFocus |
                ImGuiWindowFlags_NoNavFocus |
                ImGuiWindowFlags_NoDocking;

            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.02f, 0.025f, 0.03f, 0.82f));
            ImGui::Begin("##MeshConversionOverlay", nullptr, overlayFlags);
            ImGui::PopStyleColor();

            const ImVec2 available = ImGui::GetContentRegionAvail();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const ImVec2 panelSize(560.0f, 170.0f);
            const ImVec2 panelPos(
                origin.x + (available.x - panelSize.x) * 0.5f,
                origin.y + (available.y - panelSize.y) * 0.45f);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(panelPos, ImVec2(panelPos.x + panelSize.x, panelPos.y + panelSize.y), IM_COL32(12, 16, 22, 245), 14.0f);
            drawList->AddRect(panelPos, ImVec2(panelPos.x + panelSize.x, panelPos.y + panelSize.y), IM_COL32(82, 192, 230, 180), 14.0f, 0, 1.25f);
            drawList->AddText(ImVec2(panelPos.x + 24.0f, panelPos.y + 18.0f), IM_COL32(82, 192, 230, 255), "Converting Meshes");
            drawList->AddText(ImVec2(panelPos.x + 24.0f, panelPos.y + 46.0f), IM_COL32(226, 233, 239, 255), "Building native .neo-mesh assets for faster editor, collision, and physics use.");

            const float progress = meshConversionTotal_ > 0
                ? std::clamp(static_cast<float>(meshConversionCompleted_) / static_cast<float>(meshConversionTotal_), 0.0f, 1.0f)
                : 0.0f;
            ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 84.0f));
            ImGui::ProgressBar(progress, ImVec2(panelSize.x - 48.0f, 24.0f));

            ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 122.0f));
            ImGui::TextDisabled("Processed %zu / %zu", meshConversionCompleted_, meshConversionTotal_);
            if (!meshConversionCurrent_.empty())
            {
                ImGui::SetCursorScreenPos(ImVec2(panelPos.x + 24.0f, panelPos.y + 144.0f));
                ImGui::TextDisabled("Current: %s", meshConversionCurrent_.c_str());
            }

            ImGui::End();
        }

        void BeginEditorDockHost(const ImVec2& pos, const ImVec2& size, ImGuiID viewportId)
        {
            ImGui::SetNextWindowPos(pos);
            ImGui::SetNextWindowSize(size);
            ImGui::SetNextWindowViewport(viewportId);

            constexpr ImGuiWindowFlags hostFlags =
                ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoBringToFrontOnFocus |
                ImGuiWindowFlags_NoNavFocus |
                ImGuiWindowFlags_NoDocking |
                ImGuiWindowFlags_NoBackground;

            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
            ImGui::Begin("##NeoEngineDockHost", nullptr, hostFlags);

            const ImGuiID dockspaceId = ImGui::GetID("NeoEngineDockSpace");
            if (!dockLayoutInitialized_)
            {
                SetupDockLayout(dockspaceId, size);
            }

            ImGui::DockSpace(dockspaceId, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_PassthruCentralNode);

            ImGui::PopStyleVar(2);
            ImGui::End();
        }

        void SetupDockLayout(ImGuiID dockspaceId, const ImVec2& size)
        {
            ImGui::DockBuilderRemoveNode(dockspaceId);
            ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(dockspaceId, size);

            ImGuiID dockMainId = dockspaceId;
            ImGuiID dockRightId = ImGui::DockBuilderSplitNode(dockMainId, ImGuiDir_Right, 0.33f, nullptr, &dockMainId);
            ImGuiID dockOutlinerId = dockRightId;
            ImGuiID dockInspectorId = ImGui::DockBuilderSplitNode(dockRightId, ImGuiDir_Down, 0.45f, nullptr, &dockOutlinerId);

            ImGui::DockBuilderDockWindow("Viewport", dockMainId);
            ImGui::DockBuilderDockWindow("Static Mesh Editor", dockMainId);
            ImGui::DockBuilderDockWindow("Outliner", dockOutlinerId);
            ImGui::DockBuilderDockWindow("Inspector", dockInspectorId);
            ImGui::DockBuilderFinish(dockspaceId);

            viewportDockId_ = dockMainId;
            dockLayoutInitialized_ = true;
        }

        void DrawInspectorWindow()
        {
            ImGui::Begin("Inspector");
            if (ImGui::BeginChild("##InspectorScroll", ImVec2(0.0f, 0.0f), false, ImGuiWindowFlags_AlwaysVerticalScrollbar))
            {
                ImGui::TextDisabled("Selection Details");
                ImGui::Separator();

                SceneNodeState* selectedNode = PrimarySelectedSceneNode();
                if (selectedNode == nullptr)
                {
                    ImGui::TextDisabled("Nothing is selected.");
                    ImGui::Spacing();
                    ImGui::TextWrapped("Click an object in the viewport or outliner to inspect it.");
                    ImGui::TextWrapped("Hold Ctrl to toggle selection. Hold Shift to add more objects.");
                    ImGui::EndChild();
                    ImGui::End();
                    return;
                }

                const std::size_t selectedCount = SelectedSceneNodeCount();
                if (selectedCount > 1)
                {
                    ImGui::Text("%zu objects selected", selectedCount);
                    ImGui::TextDisabled("Primary selection editing is shown below.");
                    ImGui::Separator();
                }

                SceneNodeState& node = *selectedNode;
                const int selectedNodeIndex = PrimarySelectedSceneNodeIndex();
                ImGui::Text("Name: %s", node.name.c_str());
                ImGui::Text("Kind: %s", SceneNodeKindLabel(node.kind));
                ImGui::Text("Session: %s", SimulationStatusLabel());
                ImGui::Text("Tool: %s", GizmoModeLabel(gizmoMode_));
                ImGui::Spacing();

                switch (node.kind)
                {
                case SceneNodeKind::EditorCamera:
                case SceneNodeKind::SceneCamera:
                {
                    ImGui::TextDisabled("Camera");
                    ImGui::Separator();

                    ImGui::BeginDisabled(viewportMode_ == ViewportMode::Play);
                    ImGui::TextUnformatted("Position");
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat3("##CameraPosition", node.transform.position.data(), 0.05f, -10000.0f, 10000.0f, "%.2f"))
                    {
                        BeginSceneEditTransaction();
                        ApplySceneNodeEdits(node);
                        MarkProjectDirty();
                    }

                    std::array<float, 2> cameraAngles{ node.transform.rotation[0], node.transform.rotation[1] };
                    ImGui::TextUnformatted("Pitch / Yaw");
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat2("##CameraAngles", cameraAngles.data(), 0.25f, -180.0f, 180.0f, "%.1f deg"))
                    {
                        BeginSceneEditTransaction();
                        node.transform.rotation[0] = std::clamp(cameraAngles[0], -89.0f, 89.0f);
                        node.transform.rotation[1] = cameraAngles[1];
                        ApplySceneNodeEdits(node);
                        MarkProjectDirty();
                    }

                    if (node.kind == SceneNodeKind::EditorCamera)
                    {
                        ImGui::TextUnformatted("Movement");
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::DragFloat("##CameraSpeed", &camera_.moveSpeed, 0.05f, 0.5f, 40.0f, "%.2f units/s"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::DragFloat("##CameraLook", &camera_.lookSensitivity, 0.0025f, 0.02f, 0.75f, "%.3f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                    }
                    ImGui::EndDisabled();
                    break;
                }
                case SceneNodeKind::PhysicsFloor:
                {
                    ImGui::TextDisabled("Legacy Physics Floor Mesh");
                    ImGui::Separator();
                    DrawMaterialControls(node);
                    ImGui::Spacing();
                    ImGui::Separator();
                    ImGui::TextWrapped("This legacy scene node is only a visible mesh now. Physics collision is authored per mesh asset in the Static Mesh Editor.");
                    ImGui::Spacing();
                    ImGui::Text("Center: %.2f, %.2f, %.2f",
                        node.transform.position[0],
                        node.transform.position[1],
                        node.transform.position[2]);
                    ImGui::Text("Scale: %.2f, %.2f, %.2f",
                        node.transform.scale[0],
                        node.transform.scale[1],
                        node.transform.scale[2]);
                    break;
                }
                case SceneNodeKind::DynamicBox:
                case SceneNodeKind::StaticBox:
                {
                    ImGui::TextDisabled("Cube");
                    ImGui::Separator();
                    DrawMaterialControls(node);
                    DrawMobilityPhysicsControls(node, selectedNodeIndex);
                    ImGui::Spacing();
                    ImGui::TextDisabled("Transform");
                    ImGui::Separator();

                    ImGui::BeginDisabled(viewportMode_ == ViewportMode::Play);
                    ImGui::TextUnformatted("Position");
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat3("##DynamicBoxPosition", node.transform.position.data(), 0.05f, -10000.0f, 10000.0f, "%.2f"))
                    {
                        BeginSceneEditTransaction();
                        ApplySceneNodeEdits(node);
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Rotation");
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat3("##DynamicBoxRotation", node.transform.rotation.data(), 0.25f, -360.0f, 360.0f, "%.1f deg"))
                    {
                        BeginSceneEditTransaction();
                        ApplySceneNodeEdits(node);
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Scale");
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat3("##DynamicBoxScale", node.transform.scale.data(), 0.02f, 0.05f, 100.0f, "%.2f"))
                    {
                        BeginSceneEditTransaction();
                        node.transform.scale[0] = std::max(0.05f, node.transform.scale[0]);
                        node.transform.scale[1] = std::max(0.05f, node.transform.scale[1]);
                        node.transform.scale[2] = std::max(0.05f, node.transform.scale[2]);
                        ApplySceneNodeEdits(node);
                        MarkProjectDirty();
                    }
                    if (ImGui::Button("Reset Cube"))
                    {
                        PushUndoSnapshot();
                        node.transform.position = { 0.0f, 3.0f, 0.0f };
                        node.transform.rotation = { 0.0f, 0.0f, 0.0f };
                        node.transform.scale = { 1.0f, 1.0f, 1.0f };
                        ApplySceneNodeEdits(node);
                        MarkProjectDirty();
                    }
                    ImGui::EndDisabled();

                    if (node.physics.simulate)
                    {
                        const int nodeIndex = PrimarySelectedSceneNodeIndex();
                        TransformState physicsTransform = node.transform;
                        const bool hasRuntimeBody = viewportMode_ == ViewportMode::Play
                            && physics_.TryGetSceneBodyTransform(nodeIndex, physicsTransform);
                        const Vec3 boxVelocity = physics_.GetSceneBodyVelocity(nodeIndex);
                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::TextDisabled("Physics Snapshot");
                        ImGui::Text("Runtime: %s", hasRuntimeBody ? "Active" : "Waiting for Play");
                        ImGui::Text("Runtime Position: %.2f, %.2f, %.2f",
                            physicsTransform.position[0],
                            physicsTransform.position[1],
                            physicsTransform.position[2]);
                        ImGui::Text("Velocity: %.2f, %.2f, %.2f",
                            static_cast<double>(boxVelocity.GetX()),
                            static_cast<double>(boxVelocity.GetY()),
                            static_cast<double>(boxVelocity.GetZ()));
                    }
                    break;
                }
                case SceneNodeKind::StaticMesh:
                {
                    ImGui::TextDisabled("Static Mesh");
                    ImGui::Separator();
                    ImGui::Text("Asset: %s", node.assetPath.empty() ? "<unset>" : node.assetPath.c_str());
                    ImGui::Text("Shader: %s", node.material.shaderPath.empty() ? "<unset>" : node.material.shaderPath.c_str());

                    DrawMaterialControls(node);
                    DrawMobilityPhysicsControls(node, selectedNodeIndex);
                    ImGui::Spacing();
                    ImGui::TextDisabled("Transform");
                    ImGui::Separator();
                    ImGui::BeginDisabled(viewportMode_ == ViewportMode::Play);
                    ImGui::TextUnformatted("Position");
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat3("##StaticMeshPosition", node.transform.position.data(), 0.05f, -10000.0f, 10000.0f, "%.2f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Rotation");
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat3("##StaticMeshRotation", node.transform.rotation.data(), 0.25f, -360.0f, 360.0f, "%.1f deg"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::TextUnformatted("Scale");
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::DragFloat3("##StaticMeshScale", node.transform.scale.data(), 0.02f, 0.05f, 100.0f, "%.2f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::EndDisabled();
                    break;
                }
                case SceneNodeKind::DirectionalLight:
                case SceneNodeKind::PointLight:
                {
                    ImGui::TextDisabled(node.kind == SceneNodeKind::DirectionalLight ? "Directional Light" : "Point Light");
                    ImGui::Separator();
                    ImGui::BeginDisabled(viewportMode_ == ViewportMode::Play);
                    if (node.kind == SceneNodeKind::DirectionalLight)
                    {
                        if (DrawInspectorInputFloat3("Rotation", "##DirectionalLightRotation", node.transform.rotation.data(), "%.3f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                        if (DrawInspectorInputFloat("Specular Softness", "##DirectionalLightSpecularSoftness", &node.light.sourceRadius, 0.01f, 0.1f, "%.3f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                        ImGui::Spacing();
                        ImGui::TextDisabled("Visible Sun");
                        if (DrawInspectorInputFloat("Sun Intensity", "##DirectionalLightSunIntensity", &node.light.sunIntensity, 0.01f, 0.1f, "%.3f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                        if (DrawInspectorInputFloat("Sun Size", "##DirectionalLightSunSize", &node.light.sunSize, 0.00025f, 0.01f, "%.5f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                    }
                    else
                    {
                        ImGui::TextUnformatted("Position");
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::DragFloat3("##PointLightPosition", node.transform.position.data(), 0.05f, -10000.0f, 10000.0f, "%.2f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                        if (ImGui::DragFloat("Range", &node.light.range, 0.1f, 0.1f, 1000.0f, "%.2f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                        if (ImGui::DragFloat("Source Radius", &node.light.sourceRadius, 0.01f, 0.01f, 25.0f, "%.2f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                        if (ImGui::DragFloat("Falloff", &node.light.falloff, 0.05f, 0.25f, 8.0f, "%.2f"))
                        {
                            BeginSceneEditTransaction();
                            MarkProjectDirty();
                        }
                    }
                    if (DrawInspectorColor3("Color", "##LightColor", node.light.color.data()))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    if (DrawInspectorInputFloat("Intensity", "##LightIntensity", &node.light.intensity, 0.1f, 1.0f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    if (DrawInspectorInputFloat("Diffuse Strength", "##LightDiffuseStrength", &node.light.diffuseStrength, 0.01f, 0.1f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    if (DrawInspectorInputFloat("Specular Strength", "##LightSpecularStrength", &node.light.specularStrength, 0.01f, 0.1f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::EndDisabled();
                    break;
                }
                case SceneNodeKind::SkyAtmosphere:
                {
                    ImGui::TextDisabled("Sky Atmosphere");
                    ImGui::Separator();
                    ImGui::TextWrapped("Adds a visible environment background only when this node exists. Without it, empty pixels are left as no environment.");
                    ImGui::BeginDisabled(viewportMode_ == ViewportMode::Play);
                    if (DrawInspectorColor3("Zenith", "##SkyAtmosphereZenith", node.light.color.data()))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    if (DrawInspectorColor3("Horizon", "##SkyAtmosphereHorizon", node.sky.horizonColor.data()))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    if (DrawInspectorColor3("Ground", "##SkyAtmosphereGround", node.sky.groundColor.data()))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    if (DrawInspectorInputFloat("Intensity", "##SkyAtmosphereIntensity", &node.light.intensity, 0.01f, 0.1f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    if (DrawInspectorInputFloat("Density", "##SkyAtmosphereDensity", &node.sky.density, 0.01f, 0.1f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    if (DrawInspectorInputFloat("Haze", "##SkyAtmosphereHaze", &node.sky.haze, 0.01f, 0.1f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::EndDisabled();
                    break;
                }
                case SceneNodeKind::SkyLight:
                {
                    ImGui::TextDisabled("Sky Light");
                    ImGui::Separator();
                    ImGui::TextWrapped("Adds low-cost ambient environment light for PBR materials. It does not draw a sky by itself.");
                    ImGui::BeginDisabled(viewportMode_ == ViewportMode::Play);
                    if (DrawInspectorColor3("Color", "##SkyLightColor", node.light.color.data()))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    if (DrawInspectorColor3("Ground Color", "##SkyLightGroundColor", node.sky.groundColor.data()))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    if (DrawInspectorInputFloat("Intensity", "##SkyLightIntensity", &node.light.intensity, 0.01f, 0.1f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    if (DrawInspectorInputFloat("Diffuse Strength", "##SkyLightDiffuseStrength", &node.light.diffuseStrength, 0.01f, 0.1f, "%.3f"))
                    {
                        BeginSceneEditTransaction();
                        MarkProjectDirty();
                    }
                    ImGui::EndDisabled();
                    break;
                }
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::TextDisabled("Notes");
                ImGui::PushTextWrapPos();
                ImGui::TextWrapped("The outliner shows runtime-backed objects now: camera, static floor, cubes, imported meshes, lights, and sky nodes.");
                ImGui::TextWrapped("Camera controls stay in the viewport: hold RMB and use WASD / Q / E.");
                ImGui::TextWrapped("Use W / R / S or the toolbar buttons to switch translate, rotate, and scale.");
                ImGui::TextWrapped("Multi-selection is supported for selection flow. Transform editing still applies to the primary selection.");
                ImGui::PopTextWrapPos();
            }
            ImGui::EndChild();
            ImGui::End();
        }

        void MarkProjectDirty()
        {
            if (!currentProject_.IsValid())
            {
                return;
            }

            const bool wasDirty = projectDirty_;
            projectDirty_ = true;
            saveStatusMessage_ = "Unsaved changes";
            saveStatusTimer_ = 1.5f;
            if (!wasDirty)
            {
                UpdateWindowTitle();
            }
        }

        void DrawSelectedStaticMeshScreenOutlines(ImDrawList* drawList, const ImVec2& canvasPos, const ImVec2& canvasSize)
        {
            if (drawList == nullptr || canvasSize.x <= 1.0f || canvasSize.y <= 1.0f || !currentProject_.IsValid())
            {
                return;
            }

            if (selectionOutlineCache_.size() != sceneNodes_.size())
            {
                selectionOutlineCache_.assign(sceneNodes_.size(), CachedSelectionOutline{});
            }

            const Vec3f cameraPosition{ camera_.position[0], camera_.position[1], camera_.position[2] };
            const Vec3f cameraForward = GetCameraForward(camera_.yawDegrees, camera_.pitchDegrees);
            const Mat4f viewMatrix = LookAtLH(cameraPosition, cameraPosition + cameraForward, Vec3f{ 0.0f, 1.0f, 0.0f });
            const Mat4f projectionMatrix = PerspectiveFovLH(65.0f, std::max(0.001f, canvasSize.x) / std::max(0.001f, canvasSize.y), 0.1f, 500.0f);
            const Mat4f viewProj = Multiply(projectionMatrix, viewMatrix);

            for (std::size_t index = 0; index < sceneNodes_.size() && index < selectedSceneNodes_.size(); ++index)
            {
                if (!selectedSceneNodes_[index])
                {
                    continue;
                }

                const SceneNodeState& node = sceneNodes_[index];
                if (node.kind != SceneNodeKind::StaticMesh || node.assetPath.empty())
                {
                    continue;
                }

                const TransformState transform = SceneNodeDisplayTransform(static_cast<int>(index), node);
                CachedSelectionOutline& cachedOutline = selectionOutlineCache_[index];
                const bool cacheValid = cachedOutline.valid
                    && cachedOutline.assetPath == node.assetPath
                    && cachedOutline.transform.position == transform.position
                    && cachedOutline.transform.rotation == transform.rotation
                    && cachedOutline.transform.scale == transform.scale
                    && cachedOutline.cameraPosition == camera_.position
                    && cachedOutline.cameraYaw == camera_.yawDegrees
                    && cachedOutline.cameraPitch == camera_.pitchDegrees
                    && cachedOutline.canvasPos.x == canvasPos.x
                    && cachedOutline.canvasPos.y == canvasPos.y
                    && cachedOutline.canvasSize.x == canvasSize.x
                    && cachedOutline.canvasSize.y == canvasSize.y;

                if (!cacheValid)
                {
                    const std::vector<Vec3f>* outlinePoints = nullptr;
                    if (!renderer_.TryGetMeshSelectionOutlinePoints(currentProject_.ContentPath(), node.assetPath, outlinePoints)
                        || outlinePoints == nullptr
                        || outlinePoints->size() < 3)
                    {
                        cachedOutline = CachedSelectionOutline{};
                        continue;
                    }

                    const Mat4f model = ComposeTransform(transform);
                    selectionOutlineProjectedScratch_.clear();
                    selectionOutlineProjectedScratch_.reserve(outlinePoints->size());
                    for (const Vec3f& localPoint : *outlinePoints)
                    {
                        const Vec3f worldPoint = ExtractPoint3(TransformPoint(localPoint, model));
                        ImVec2 screenPoint{};
                        if (ProjectToViewport(worldPoint, viewProj, canvasPos, canvasSize, screenPoint))
                        {
                            selectionOutlineProjectedScratch_.push_back(screenPoint);
                        }
                    }

                    cachedOutline.hull = BuildConvexHull(selectionOutlineProjectedScratch_);
                    cachedOutline.assetPath = node.assetPath;
                    cachedOutline.transform = transform;
                    cachedOutline.cameraPosition = camera_.position;
                    cachedOutline.cameraYaw = camera_.yawDegrees;
                    cachedOutline.cameraPitch = camera_.pitchDegrees;
                    cachedOutline.canvasPos = canvasPos;
                    cachedOutline.canvasSize = canvasSize;
                    cachedOutline.valid = cachedOutline.hull.size() >= 3;
                }

                if (!cachedOutline.valid || cachedOutline.hull.size() < 3)
                {
                    continue;
                }

                constexpr ImU32 shadowColor = IM_COL32(0, 0, 0, 230);
                constexpr ImU32 outerColor = IM_COL32(255, 255, 255, 235);
                constexpr ImU32 outlineColor = IM_COL32(88, 218, 255, 255);
                const std::vector<ImVec2>& hull = cachedOutline.hull;
                for (std::size_t pointIndex = 0; pointIndex < hull.size(); ++pointIndex)
                {
                    const ImVec2& a = hull[pointIndex];
                    const ImVec2& b = hull[(pointIndex + 1) % hull.size()];
                    drawList->AddLine(a, b, shadowColor, 6.0f);
                }
                for (std::size_t pointIndex = 0; pointIndex < hull.size(); ++pointIndex)
                {
                    const ImVec2& a = hull[pointIndex];
                    const ImVec2& b = hull[(pointIndex + 1) % hull.size()];
                    drawList->AddLine(a, b, outerColor, 3.0f);
                }
                for (std::size_t pointIndex = 0; pointIndex < hull.size(); ++pointIndex)
                {
                    const ImVec2& a = hull[pointIndex];
                    const ImVec2& b = hull[(pointIndex + 1) % hull.size()];
                    drawList->AddLine(a, b, outlineColor, 1.6f);
                }
            }
        }

        void DrawViewportWindow(float deltaSeconds)
        {
            const float instantFrameMs = deltaSeconds * 1000.0f;
            const float instantFrameFps = deltaSeconds > 0.000001f ? 1.0f / deltaSeconds : 0.0f;
            const float statsSmoothing = std::clamp(deltaSeconds * 12.0f, 0.0f, 1.0f);
            if (smoothedFrameMs_ <= 0.0f)
            {
                smoothedFrameMs_ = instantFrameMs;
            }
            else
            {
                smoothedFrameMs_ += (instantFrameMs - smoothedFrameMs_) * statsSmoothing;
            }

            if (smoothedFrameFps_ <= 0.0f)
            {
                smoothedFrameFps_ = instantFrameFps;
            }
            else
            {
                smoothedFrameFps_ += (instantFrameFps - smoothedFrameFps_) * statsSmoothing;
            }

            bool requestLauncher = false;
            const bool visible = ImGui::Begin("Viewport");
            if (!visible)
            {
                viewportCameraActive_ = false;
                if (GetCapture() == hwnd_)
                {
                    ReleaseCapture();
                }
                ImGui::End();
                return;
            }
            auto drawToolbarButton = [&](const char* label, bool active, bool enabled, const ImVec2& size)
                {
                    bool pressed = false;
                    if (!enabled)
                    {
                        ImGui::BeginDisabled();
                    }
                    if (active)
                    {
                        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(50, 112, 148, 255));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(58, 130, 171, 255));
                        ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(43, 96, 126, 255));
                    }
                    pressed = ImGui::Button(label, size);
                    if (active)
                    {
                        ImGui::PopStyleColor(3);
                    }
                    if (!enabled)
                    {
                        ImGui::EndDisabled();
                    }
                    return pressed;
                };

            ImGui::TextDisabled("Scene View");
            ImGui::SameLine();
            ImGui::TextDisabled("| %s", SimulationStatusLabel());
            ImGui::SameLine();
            ImGui::TextDisabled("| %s", projectDirty_ ? "Unsaved changes" : "Saved");
            ImGui::Separator();

            ImGui::TextDisabled("Session");
            ImGui::SameLine();
            if (drawToolbarButton("Play", viewportMode_ == ViewportMode::Play && !simulationPaused_, true, ImVec2(68.0f, 0.0f)))
            {
                StartSimulation();
            }
            ImGui::SameLine();
            if (drawToolbarButton("Pause", IsSimulationPaused(), viewportMode_ == ViewportMode::Play, ImVec2(68.0f, 0.0f)))
            {
                PauseSimulation();
            }
            ImGui::SameLine();
            if (drawToolbarButton("Stop", viewportMode_ == ViewportMode::Edit, viewportMode_ == ViewportMode::Play, ImVec2(68.0f, 0.0f)))
            {
                StopSimulation();
            }
            ImGui::SameLine(0.0f, 18.0f);
            ImGui::TextDisabled("Tool");
            ImGui::SameLine();
            if (drawToolbarButton("Translate (W)", gizmoMode_ == GizmoMode::Translate, true, ImVec2(110.0f, 0.0f)))
            {
                gizmoMode_ = GizmoMode::Translate;
                MarkProjectDirty();
            }
            ImGui::SameLine();
            if (drawToolbarButton("Rotate (R)", gizmoMode_ == GizmoMode::Rotate, true, ImVec2(98.0f, 0.0f)))
            {
                gizmoMode_ = GizmoMode::Rotate;
                MarkProjectDirty();
            }
            ImGui::SameLine();
            if (drawToolbarButton("Scale (S)", gizmoMode_ == GizmoMode::Scale, true, ImVec2(92.0f, 0.0f)))
            {
                gizmoMode_ = GizmoMode::Scale;
                MarkProjectDirty();
            }
            ImGui::SameLine(0.0f, 18.0f);
            if (ImGui::Button("Save", ImVec2(64.0f, 0.0f)))
            {
                SaveAll();
            }
            ImGui::SameLine();
            if (ImGui::Button("Stats", ImVec2(64.0f, 0.0f)))
            {
                ImGui::OpenPopup("##ViewportStatsPopup");
            }
            if (ImGui::BeginPopup("##ViewportStatsPopup"))
            {
                ImGui::TextDisabled("Choose a stat to show");
                ImGui::Separator();
                if (ImGui::Selectable("FPS", statsDisplayMode_ == StatsDisplayMode::Fps))
                {
                    if (statsDisplayMode_ != StatsDisplayMode::Fps)
                    {
                        statsDisplayMode_ = StatsDisplayMode::Fps;
                        MarkProjectDirty();
                    }
                }
                if (ImGui::Selectable("ms", statsDisplayMode_ == StatsDisplayMode::Ms))
                {
                    if (statsDisplayMode_ != StatsDisplayMode::Ms)
                    {
                        statsDisplayMode_ = StatsDisplayMode::Ms;
                        MarkProjectDirty();
                    }
                }
                if (ImGui::Selectable("FPS + ms", statsDisplayMode_ == StatsDisplayMode::FpsAndMs))
                {
                    if (statsDisplayMode_ != StatsDisplayMode::FpsAndMs)
                    {
                        statsDisplayMode_ = StatsDisplayMode::FpsAndMs;
                        MarkProjectDirty();
                    }
                }
                ImGui::EndPopup();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%s", StatsDisplayModeLabel(statsDisplayMode_));
            ImGui::SameLine();
            if (ImGui::Button("Launcher", ImVec2(78.0f, 0.0f)))
            {
                requestLauncher = true;
            }
            ImGui::Separator();

            const ImVec2 canvasPos = ImGui::GetCursorScreenPos();
            ImVec2 canvasSize = ImGui::GetContentRegionAvail();
            canvasSize.x = std::max(canvasSize.x, 16.0f);
            canvasSize.y = std::max(canvasSize.y, 16.0f);

            renderer_.RenderScene(
                sceneNodes_,
                selectedSceneNodes_,
                camera_,
                physics_,
                currentProject_.ContentPath(),
                viewportMode_,
                gizmoMode_,
                PrimarySelectedSceneNodeIndex(),
                GizmoAxis::None,
                canvasPos,
                canvasSize);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            const ImVec2 canvasMax(canvasPos.x + canvasSize.x, canvasPos.y + canvasSize.y);
            const ImU32 accent = IM_COL32(82, 192, 230, 255);
            const ImU32 subtle = IM_COL32(144, 159, 170, 255);
            const ImU32 panelBg = IM_COL32(8, 11, 16, 255);

            if (renderer_.SceneTextureId() != 0)
            {
                ImGui::Image(renderer_.SceneTextureId(), canvasSize);
            }
            else
            {
                ImGui::InvisibleButton("##ViewportCanvas", canvasSize);
                drawList->AddRectFilled(canvasPos, canvasMax, panelBg);
            }

            const bool viewportHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
            DrawSelectedStaticMeshScreenOutlines(drawList, canvasPos, canvasSize);

            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("NEO_MESH_ASSET"))
                {
                    const char* droppedPath = static_cast<const char*>(payload->Data);
                    if (droppedPath != nullptr && payload->DataSize > 1)
                    {
                        AddStaticMeshNode(std::string(droppedPath, static_cast<std::size_t>(payload->DataSize) - 1));
                    }
                }
                ImGui::EndDragDropTarget();
            }

            UpdateViewportGizmoHotkeys(viewportHovered);

            const bool selectionModifierDown = IsCtrlModifierDown() || IsShiftModifierDown();
            const bool gizmoUsing = selectionModifierDown ? false : DrawViewportImGuizmo(canvasPos, canvasSize);
            const bool gizmoHovered = !selectionModifierDown && ImGuizmo::IsOver();
            HandleViewportSelection(canvasPos, canvasSize, viewportHovered, gizmoUsing || gizmoHovered);
            UpdateViewportCamera(deltaSeconds, viewportHovered && !gizmoUsing && !gizmoHovered);

            const ImVec2 controlsSize(258.0f, 76.0f);
            const ImVec2 controlsPos(
                std::max(canvasPos.x + 16.0f, canvasMax.x - controlsSize.x - 16.0f),
                canvasPos.y + 16.0f);
            drawList->AddRectFilled(
                controlsPos,
                ImVec2(controlsPos.x + controlsSize.x, controlsPos.y + controlsSize.y),
                IM_COL32(7, 10, 14, 210),
                10.0f);
            drawList->AddRect(
                controlsPos,
                ImVec2(controlsPos.x + controlsSize.x, controlsPos.y + controlsSize.y),
                IM_COL32(78, 96, 114, 180),
                10.0f,
                0,
                1.0f);
            drawList->AddText(ImVec2(controlsPos.x + 12.0f, controlsPos.y + 10.0f), accent, "Viewport Controls");
            drawList->AddText(ImVec2(controlsPos.x + 12.0f, controlsPos.y + 30.0f), subtle, "RMB look | RMB + WASD fly");
            drawList->AddText(ImVec2(controlsPos.x + 12.0f, controlsPos.y + 48.0f), subtle, "Shift fast | Alt slow");
            drawList->AddText(ImVec2(controlsPos.x + 12.0f, controlsPos.y + 64.0f), subtle, "W/R/S tool | Ctrl toggle | Shift add");

            const std::string footerText = std::string(SimulationStatusLabel()) + " | " + GizmoModeLabel(gizmoMode_);
            drawList->AddText(ImVec2(canvasPos.x + 16.0f, canvasMax.y - 24.0f), subtle, footerText.c_str());

            std::string statsText;
            switch (statsDisplayMode_)
            {
            case StatsDisplayMode::Fps:
            {
                char buffer[64];
                std::snprintf(buffer, sizeof(buffer), "FPS %.0f", smoothedFrameFps_);
                statsText = buffer;
                break;
            }
            case StatsDisplayMode::Ms:
            {
                char buffer[64];
                std::snprintf(buffer, sizeof(buffer), "%.2f ms", smoothedFrameMs_);
                statsText = buffer;
                break;
            }
            case StatsDisplayMode::FpsAndMs:
            {
                char buffer[96];
                std::snprintf(buffer, sizeof(buffer), "FPS %.0f | %.2f ms", smoothedFrameFps_, smoothedFrameMs_);
                statsText = buffer;
                break;
            }
            }

            if (!statsText.empty())
            {
                const ImVec2 statsTextSize = ImGui::CalcTextSize(statsText.c_str());
                const ImVec2 statsBadgeSize(statsTextSize.x + 24.0f, statsTextSize.y + 12.0f);
                const ImVec2 statsBadgePos(
                    std::max(canvasPos.x + 16.0f, canvasPos.x + canvasSize.x - statsBadgeSize.x - 16.0f),
                    controlsPos.y + controlsSize.y + 12.0f);
                drawList->AddRectFilled(
                    statsBadgePos,
                    ImVec2(statsBadgePos.x + statsBadgeSize.x, statsBadgePos.y + statsBadgeSize.y),
                    IM_COL32(7, 10, 14, 220),
                    8.0f);
                drawList->AddRect(
                    statsBadgePos,
                    ImVec2(statsBadgePos.x + statsBadgeSize.x, statsBadgePos.y + statsBadgeSize.y),
                    IM_COL32(78, 96, 114, 180),
                    8.0f,
                    0,
                    1.0f);
                drawList->AddText(ImVec2(statsBadgePos.x + 12.0f, statsBadgePos.y + 6.0f), accent, statsText.c_str());
            }
            ImGui::End();
            if (requestLauncher)
            {
                ReturnToLauncher();
            }
        }

        void DrawOutlinerWindow()
        {
            ImGui::Begin("Outliner");
            ImGui::TextDisabled("Scene Hierarchy");
            ImGui::SameLine();
            ImGui::TextDisabled("| %zu selected", SelectedSceneNodeCount());
            ImGui::SameLine();
            if (ImGui::Button("+", ImVec2(24.0f, 0.0f)))
            {
                ImGui::OpenPopup("##AddSceneNodePopup");
            }
            if (ImGui::BeginPopup("##AddSceneNodePopup"))
            {
                ImGui::TextDisabled("Add Supported Object");
                ImGui::Separator();
                if (ImGui::Selectable("Camera"))
                {
                    AddSceneNode(SceneNodeKind::SceneCamera);
                }
                if (ImGui::Selectable("Cube"))
                {
                    AddSceneNode(SceneNodeKind::StaticBox);
                }
                if (ImGui::Selectable("Directional Light"))
                {
                    AddSceneNode(SceneNodeKind::DirectionalLight);
                }
                if (ImGui::Selectable("Point Light"))
                {
                    AddSceneNode(SceneNodeKind::PointLight);
                }
                if (ImGui::Selectable("Sky Atmosphere"))
                {
                    AddSceneNode(SceneNodeKind::SkyAtmosphere);
                }
                if (ImGui::Selectable("Sky Light"))
                {
                    AddSceneNode(SceneNodeKind::SkyLight);
                }
                ImGui::EndPopup();
            }
            ImGui::Separator();

            if (ImGui::BeginChild("##OutlinerList", ImVec2(0.0f, 0.0f), false))
            {
                for (size_t i = 0; i < sceneNodes_.size(); ++i)
                {
                    if (!IsUserFacingSceneNodeIndex(static_cast<int>(i)))
                    {
                        continue;
                    }

                    ImGui::PushID(static_cast<int>(i));
                    const int nodeIndex = static_cast<int>(i);
                    const bool selected = IsSceneNodeSelected(nodeIndex);
                    if (ImGui::Selectable(sceneNodes_[i].name.c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick))
                    {
                        ApplySceneSelectionClick(nodeIndex, IsCtrlModifierDown(), IsShiftModifierDown());
                    }
                    if (selected && PrimarySelectedSceneNodeIndex() == nodeIndex)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                    ImGui::PopID();
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::TextDisabled("Details");
                const SceneNodeState* node = PrimarySelectedSceneNode();
                if (node == nullptr)
                {
                    ImGui::TextDisabled("Nothing selected.");
                    ImGui::TextWrapped("Select from the viewport or the outliner.");
                }
                else
                {
                    ImGui::Text("Primary: %s", node->name.c_str());
                    ImGui::Text("Kind: %s", SceneNodeKindLabel(node->kind));
                    ImGui::Text("Session: %s", SimulationStatusLabel());
                    ImGui::Text("Tool: %s", GizmoModeLabel(gizmoMode_));
                    if (SelectedSceneNodeCount() > 1)
                    {
                        ImGui::TextDisabled("Editing uses the primary selection.");
                    }
                    if (node->kind == SceneNodeKind::EditorCamera || node->kind == SceneNodeKind::SceneCamera)
                    {
                        ImGui::Text("Camera is controlled directly in the viewport.");
                    }
                    else if (node->kind == SceneNodeKind::PhysicsFloor)
                    {
                        ImGui::Text("Static collider preview.");
                    }
                    else if (node->kind == SceneNodeKind::DynamicBox || node->kind == SceneNodeKind::StaticBox)
                    {
                        ImGui::Text("Mobility: %s", NodeMobilityLabel(node->mobility));
                        ImGui::Text("Physics: %s", node->physics.simulate ? "Simulated" : "Off");
                    }
                    else if (node->kind == SceneNodeKind::StaticMesh)
                    {
                        ImGui::Text("Imported mesh instance.");
                        ImGui::Text("Mobility: %s", NodeMobilityLabel(node->mobility));
                        ImGui::Text("Physics: %s", node->physics.simulate ? "Simulated" : "Off");
                    }
                    else if (node->kind == SceneNodeKind::DirectionalLight)
                    {
                        ImGui::Text("Directional light.");
                    }
                    else if (node->kind == SceneNodeKind::PointLight)
                    {
                        ImGui::Text("Point light.");
                    }
                    else if (node->kind == SceneNodeKind::SkyAtmosphere)
                    {
                        ImGui::Text("Optional sky atmosphere.");
                    }
                    else if (node->kind == SceneNodeKind::SkyLight)
                    {
                        ImGui::Text("Ambient sky light.");
                    }
                }
            }
            ImGui::EndChild();
            ImGui::End();
        }

        void UpdateViewportCamera(float deltaSeconds, bool viewportHovered)
        {
            const bool windowFocused = GetForegroundWindow() == hwnd_;
            const bool rightMouseDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;

            if (!viewportCameraActive_)
            {
                if (!windowFocused || !viewportHovered || !rightMouseDown)
                {
                    return;
                }

                viewportCameraActive_ = true;
                SetCapture(hwnd_);
                GetCursorPos(&viewportCameraAnchorScreen_);
            }

            if (!windowFocused || !rightMouseDown)
            {
                viewportCameraActive_ = false;
                if (GetCapture() == hwnd_)
                {
                    ReleaseCapture();
                }
                return;
            }

            POINT currentCursorScreen{};
            GetCursorPos(&currentCursorScreen);

            const float mouseDeltaX = static_cast<float>(currentCursorScreen.x - viewportCameraAnchorScreen_.x);
            const float mouseDeltaY = static_cast<float>(currentCursorScreen.y - viewportCameraAnchorScreen_.y);

            if (std::fabs(mouseDeltaX) > 0.0f || std::fabs(mouseDeltaY) > 0.0f)
            {
                camera_.yawDegrees += mouseDeltaX * camera_.lookSensitivity;
                camera_.pitchDegrees = std::clamp(camera_.pitchDegrees - mouseDeltaY * camera_.lookSensitivity, -89.0f, 89.0f);
                SetCursorPos(viewportCameraAnchorScreen_.x, viewportCameraAnchorScreen_.y);
            }

            const bool fastMove = (GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0 || (GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0;
            const bool slowMove = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0 || (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0;

            float movementSpeed = camera_.moveSpeed;
            if (fastMove)
            {
                movementSpeed *= 3.0f;
            }
            else if (slowMove)
            {
                movementSpeed *= 0.35f;
            }

            const Vec3f forward = GetCameraForward(camera_.yawDegrees, camera_.pitchDegrees);
            const Vec3f worldUp{ 0.0f, 1.0f, 0.0f };
            Vec3f right = Cross(worldUp, Vec3f{ forward.x, 0.0f, forward.z });
            if (LengthSquared(right) <= 0.000001f)
            {
                constexpr float kPi = 3.14159265358979323846f;
                const float yawRadians = camera_.yawDegrees * kPi / 180.0f;
                right = Vec3f{ std::cos(yawRadians), 0.0f, -std::sin(yawRadians) };
            }
            right = Normalize(right);
            const Vec3f up = worldUp;

            Vec3f movement{};
            if ((GetAsyncKeyState('W') & 0x8000) != 0)
            {
                movement += forward;
            }
            if ((GetAsyncKeyState('S') & 0x8000) != 0)
            {
                movement -= forward;
            }
            if ((GetAsyncKeyState('D') & 0x8000) != 0)
            {
                movement += right;
            }
            if ((GetAsyncKeyState('A') & 0x8000) != 0)
            {
                movement -= right;
            }
            if ((GetAsyncKeyState('E') & 0x8000) != 0)
            {
                movement += up;
            }
            if ((GetAsyncKeyState('Q') & 0x8000) != 0)
            {
                movement -= up;
            }

            if (LengthSquared(movement) > 0.0001f)
            {
                movement = Normalize(movement);
                movement = movement * (movementSpeed * deltaSeconds);
                camera_.position[0] += movement.x;
                camera_.position[1] += movement.y;
                camera_.position[2] += movement.z;
            }

            SyncCameraNodeFromCameraState();
            ImGui::SetMouseCursor(ImGuiMouseCursor_None);
        }

        static const char* MeshCollisionModeLabel(MeshCollisionMode mode)
        {
            switch (mode)
            {
            case MeshCollisionMode::None:
                return "No Collision";
            case MeshCollisionMode::SimpleBox:
                return "Simple Box";
            case MeshCollisionMode::CustomBox:
                return "Custom Box";
            case MeshCollisionMode::ComplexMesh:
                return "Complex Mesh";
            case MeshCollisionMode::CustomSphere:
                return "Custom Sphere";
            case MeshCollisionMode::CustomCapsule:
                return "Custom Capsule";
            default:
                return "Simple Box";
            }
        }

        static std::string MeshAssetSettingsKey(const std::string& relativePath)
        {
            return ToLowerAsciiCopy(std::filesystem::path(relativePath).lexically_normal().generic_string());
        }

        std::filesystem::path MeshAssetSettingsPath(const std::string& relativePath) const
        {
            if (!currentProject_.IsValid() || relativePath.empty())
            {
                return {};
            }

            return (currentProject_.ContentPath() / std::filesystem::path(relativePath + ".meta")).lexically_normal();
        }

        std::filesystem::path LegacyMeshAssetSettingsPath(const std::string& relativePath) const
        {
            if (!currentProject_.IsValid() || relativePath.empty())
            {
                return {};
            }

            return (currentProject_.ContentPath() / std::filesystem::path(relativePath + ".neo-mesh")).lexically_normal();
        }

        MeshCollisionSettings LoadMeshCollisionSettings(const std::string& relativePath) const
        {
            MeshCollisionSettings settings{};
            std::filesystem::path settingsPath = MeshAssetSettingsPath(relativePath);
            if (settingsPath.empty())
            {
                return settings;
            }

            std::error_code ec;
            if (!std::filesystem::exists(settingsPath, ec))
            {
                const std::filesystem::path legacySettingsPath = LegacyMeshAssetSettingsPath(relativePath);
                if (!legacySettingsPath.empty() && std::filesystem::exists(legacySettingsPath, ec))
                {
                    settingsPath = legacySettingsPath;
                }
            }

            std::ifstream file(settingsPath);
            if (!file)
            {
                return settings;
            }

            std::string line;
            while (std::getline(file, line))
            {
                const std::size_t equals = line.find('=');
                if (equals == std::string::npos)
                {
                    continue;
                }

                const std::string key = line.substr(0, equals);
                const std::string value = line.substr(equals + 1);
                try
                {
                    if (key == "collisionMode")
                    {
                        settings.mode = static_cast<MeshCollisionMode>(std::clamp(std::stoi(value), 0, 5));
                    }
                    else if (key == "customBoxCenter")
                    {
                        std::sscanf(value.c_str(), "%f,%f,%f",
                            &settings.customBoxCenter[0],
                            &settings.customBoxCenter[1],
                            &settings.customBoxCenter[2]);
                    }
                    else if (key == "customShapeRotation")
                    {
                        std::sscanf(value.c_str(), "%f,%f,%f",
                            &settings.customShapeRotation[0],
                            &settings.customShapeRotation[1],
                            &settings.customShapeRotation[2]);
                    }
                    else if (key == "customBoxHalfExtent")
                    {
                        std::sscanf(value.c_str(), "%f,%f,%f",
                            &settings.customBoxHalfExtent[0],
                            &settings.customBoxHalfExtent[1],
                            &settings.customBoxHalfExtent[2]);
                    }
                    else if (key == "customSphereRadius")
                    {
                        settings.customSphereRadius = std::stof(value);
                    }
                    else if (key == "customCapsuleRadius")
                    {
                        settings.customCapsuleRadius = std::stof(value);
                    }
                    else if (key == "customCapsuleHalfHeight")
                    {
                        settings.customCapsuleHalfHeight = std::stof(value);
                    }
                    else if (key == "defaultScale")
                    {
                        std::sscanf(value.c_str(), "%f,%f,%f",
                            &settings.defaultScale[0],
                            &settings.defaultScale[1],
                            &settings.defaultScale[2]);
                    }
                    else if (key == "defaultShader")
                    {
                        settings.defaultShaderPath = value;
                    }
                }
                catch (...)
                {
                }
            }

            for (float& extent : settings.customBoxHalfExtent)
            {
                extent = std::max(0.025f, extent);
            }
            settings.customSphereRadius = std::max(0.025f, settings.customSphereRadius);
            settings.customCapsuleRadius = std::max(0.025f, settings.customCapsuleRadius);
            settings.customCapsuleHalfHeight = std::max(0.0f, settings.customCapsuleHalfHeight);
            for (float& scale : settings.defaultScale)
            {
                scale = std::max(0.05f, scale);
            }
            return settings;
        }

        void SaveMeshCollisionSettings(const std::string& relativePath, const MeshCollisionSettings& settings)
        {
            const std::filesystem::path settingsPath = MeshAssetSettingsPath(relativePath);
            if (settingsPath.empty())
            {
                return;
            }

            std::error_code ec;
            std::filesystem::create_directories(settingsPath.parent_path(), ec);
            std::ofstream file(settingsPath, std::ios::trunc);
            if (!file)
            {
                return;
            }

            file << "collisionMode=" << static_cast<int>(settings.mode) << '\n';
            file << "customBoxCenter="
                << settings.customBoxCenter[0] << ','
                << settings.customBoxCenter[1] << ','
                << settings.customBoxCenter[2] << '\n';
            file << "customShapeRotation="
                << settings.customShapeRotation[0] << ','
                << settings.customShapeRotation[1] << ','
                << settings.customShapeRotation[2] << '\n';
            file << "customBoxHalfExtent="
                << settings.customBoxHalfExtent[0] << ','
                << settings.customBoxHalfExtent[1] << ','
                << settings.customBoxHalfExtent[2] << '\n';
            file << "customSphereRadius=" << settings.customSphereRadius << '\n';
            file << "customCapsuleRadius=" << settings.customCapsuleRadius << '\n';
            file << "customCapsuleHalfHeight=" << settings.customCapsuleHalfHeight << '\n';
            file << "defaultScale="
                << settings.defaultScale[0] << ','
                << settings.defaultScale[1] << ','
                << settings.defaultScale[2] << '\n';
            file << "defaultShader=" << settings.defaultShaderPath << '\n';
        }

        MeshCollisionSettings& MeshCollisionSettingsForAsset(const std::string& relativePath)
        {
            const std::string key = MeshAssetSettingsKey(relativePath);
            const auto it = meshCollisionSettings_.find(key);
            if (it != meshCollisionSettings_.end())
            {
                return it->second;
            }

            MeshCollisionSettings settings = LoadMeshCollisionSettings(relativePath);
            return meshCollisionSettings_.emplace(key, settings).first->second;
        }

        void EnsureMeshCollisionSettingsLoadedForScene()
        {
            for (const SceneNodeState& node : sceneNodes_)
            {
                if (node.kind == SceneNodeKind::StaticMesh && !node.assetPath.empty())
                {
                    (void)MeshCollisionSettingsForAsset(node.assetPath);
                }
            }
        }

        void OpenStaticMeshEditor(const std::string& relativePath)
        {
            if (relativePath.empty())
            {
                return;
            }

            staticMeshEditorAssetPath_ = relativePath;
            staticMeshEditorOpen_ = true;
            (void)MeshCollisionSettingsForAsset(relativePath);
            FrameStaticMeshEditorCameraToBounds(StaticMeshPreviewForAsset(relativePath).bounds);
        }

        void RebuildPhysicsBodiesIfPlaying()
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                EnsureMeshCollisionSettingsLoadedForScene();
                physics_.RebuildSceneBodies(sceneNodes_, currentProject_.ContentPath(), meshCollisionSettings_);
            }
        }

        struct StaticMeshPreviewData
        {
            struct Triangle
            {
                Vec3f p0{};
                Vec3f p1{};
                Vec3f p2{};
                Vec3f n0{};
                Vec3f n1{};
                Vec3f n2{};
            };

            bool loaded = false;
            Bounds3f bounds{};
            std::vector<std::pair<Vec3f, Vec3f>> edges{};
            std::vector<Triangle> triangles{};
            std::string error{};
        };

        const StaticMeshPreviewData& StaticMeshPreviewForAsset(const std::string& relativePath)
        {
            const std::string key = MeshAssetSettingsKey(relativePath);
            const auto existing = staticMeshPreviewCache_.find(key);
            if (existing != staticMeshPreviewCache_.end())
            {
                return existing->second;
            }

            StaticMeshPreviewData preview{};
            const std::filesystem::path meshPath = ResolveRuntimeMeshPath(currentProject_.ContentPath(), relativePath);
            Neo::Assets::ImportedModel importedModel;
            std::string errorMessage;
            if (!Neo::Assets::LoadModel(meshPath, importedModel, errorMessage))
            {
                preview.error = errorMessage.empty() ? "Failed to load mesh preview." : errorMessage;
                return staticMeshPreviewCache_.emplace(key, std::move(preview)).first->second;
            }

            constexpr std::size_t kMaxPreviewEdges = 12000;
            constexpr std::size_t kMaxPreviewTriangles = 6000;
            for (const Neo::Assets::ImportedSubmesh& submesh : importedModel.submeshes)
            {
                if (submesh.vertices.empty() || submesh.indices.size() < 3)
                {
                    continue;
                }

                std::vector<Vec3f> positions;
                positions.reserve(submesh.vertices.size());
                std::vector<Vec3f> normals;
                normals.reserve(submesh.vertices.size());
                for (const Neo::Assets::ImportedVertex& vertex : submesh.vertices)
                {
                    Vec3f position{ vertex.position[0], vertex.position[1], vertex.position[2] };
                    positions.push_back(position);
                    normals.push_back(Normalize(Vec3f{ vertex.normal[0], vertex.normal[1], vertex.normal[2] }));
                    ExpandBounds(preview.bounds, position);
                }

                const std::size_t triangleCount = submesh.indices.size() / 3;
                struct PositionKey
                {
                    int x = 0;
                    int y = 0;
                    int z = 0;

                    bool operator==(const PositionKey& other) const
                    {
                        return x == other.x && y == other.y && z == other.z;
                    }
                };

                struct PositionKeyHash
                {
                    std::size_t operator()(const PositionKey& key) const
                    {
                        std::size_t hash = 1469598103934665603ull;
                        auto mix = [&](int value)
                            {
                                hash ^= static_cast<std::size_t>(value);
                                hash *= 1099511628211ull;
                            };
                        mix(key.x);
                        mix(key.y);
                        mix(key.z);
                        return hash;
                    }
                };

                auto makePositionKey = [](const Vec3f& position) -> PositionKey
                    {
                        constexpr float kPositionWeldScale = 10000.0f;
                        return PositionKey{
                            static_cast<int>(std::lround(position.x * kPositionWeldScale)),
                            static_cast<int>(std::lround(position.y * kPositionWeldScale)),
                            static_cast<int>(std::lround(position.z * kPositionWeldScale)) };
                    };

                std::unordered_map<PositionKey, Vec3f, PositionKeyHash> weldedNormalSums;
                weldedNormalSums.reserve(positions.size());
                for (std::size_t triangle = 0; triangle + 2 < submesh.indices.size(); triangle += 3)
                {
                    const std::uint32_t i0 = submesh.indices[triangle + 0];
                    const std::uint32_t i1 = submesh.indices[triangle + 1];
                    const std::uint32_t i2 = submesh.indices[triangle + 2];
                    if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size())
                    {
                        continue;
                    }

                    const Vec3f edge01 = positions[i1] - positions[i0];
                    const Vec3f edge02 = positions[i2] - positions[i0];
                    const Vec3f faceNormal = Normalize(Cross(edge01, edge02));
                    if (LengthSquared(faceNormal) <= 0.000001f)
                    {
                        continue;
                    }

                    weldedNormalSums[makePositionKey(positions[i0])] += faceNormal;
                    weldedNormalSums[makePositionKey(positions[i1])] += faceNormal;
                    weldedNormalSums[makePositionKey(positions[i2])] += faceNormal;
                }

                std::vector<Vec3f> smoothNormals;
                smoothNormals.reserve(positions.size());
                for (std::size_t vertexIndex = 0; vertexIndex < positions.size(); ++vertexIndex)
                {
                    Vec3f normal = normals[vertexIndex];
                    const auto normalIt = weldedNormalSums.find(makePositionKey(positions[vertexIndex]));
                    if (normalIt != weldedNormalSums.end())
                    {
                        const Vec3f weldedNormal = Normalize(normalIt->second);
                        if (LengthSquared(weldedNormal) > 0.000001f)
                        {
                            normal = weldedNormal;
                        }
                    }
                    smoothNormals.push_back(normal);
                }

                const std::size_t triangleStride = std::max<std::size_t>(1, triangleCount / std::max<std::size_t>(1, kMaxPreviewTriangles));
                for (std::size_t triangle = 0; triangle + 2 < submesh.indices.size(); triangle += 3 * triangleStride)
                {
                    const std::uint32_t i0 = submesh.indices[triangle + 0];
                    const std::uint32_t i1 = submesh.indices[triangle + 1];
                    const std::uint32_t i2 = submesh.indices[triangle + 2];
                    if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size())
                    {
                        continue;
                    }

                    if (preview.triangles.size() < kMaxPreviewTriangles)
                    {
                        const Vec3f edge01 = positions[i1] - positions[i0];
                        const Vec3f edge02 = positions[i2] - positions[i0];
                        const Vec3f faceNormal = Normalize(Cross(edge01, edge02));
                        Vec3f n0 = LengthSquared(smoothNormals[i0]) > 0.000001f ? smoothNormals[i0] : faceNormal;
                        Vec3f n1 = LengthSquared(smoothNormals[i1]) > 0.000001f ? smoothNormals[i1] : faceNormal;
                        Vec3f n2 = LengthSquared(smoothNormals[i2]) > 0.000001f ? smoothNormals[i2] : faceNormal;
                        preview.triangles.push_back(StaticMeshPreviewData::Triangle{
                            positions[i0],
                            positions[i1],
                            positions[i2],
                            n0,
                            n1,
                            n2 });
                    }

                    if (preview.edges.size() < kMaxPreviewEdges)
                    {
                        preview.edges.emplace_back(positions[i0], positions[i1]);
                        preview.edges.emplace_back(positions[i1], positions[i2]);
                        preview.edges.emplace_back(positions[i2], positions[i0]);
                    }
                }
            }

            preview.loaded = preview.bounds.valid;
            return staticMeshPreviewCache_.emplace(key, std::move(preview)).first->second;
        }

        static bool IsCustomCollisionMode(MeshCollisionMode mode)
        {
            return mode == MeshCollisionMode::CustomBox
                || mode == MeshCollisionMode::CustomSphere
                || mode == MeshCollisionMode::CustomCapsule;
        }

        static TransformState CustomCollisionTransform(const MeshCollisionSettings& settings)
        {
            TransformState transform{};
            transform.position = settings.customBoxCenter;
            transform.rotation = settings.customShapeRotation;

            if (settings.mode == MeshCollisionMode::CustomSphere)
            {
                const float diameter = std::max(0.025f, settings.customSphereRadius) * 2.0f;
                transform.scale = { diameter, diameter, diameter };
            }
            else if (settings.mode == MeshCollisionMode::CustomCapsule)
            {
                const float diameter = std::max(0.025f, settings.customCapsuleRadius) * 2.0f;
                const float height = (std::max(0.0f, settings.customCapsuleHalfHeight) + std::max(0.025f, settings.customCapsuleRadius)) * 2.0f;
                transform.scale = { diameter, height, diameter };
            }
            else
            {
                transform.scale =
                {
                    std::max(0.025f, settings.customBoxHalfExtent[0]) * 2.0f,
                    std::max(0.025f, settings.customBoxHalfExtent[1]) * 2.0f,
                    std::max(0.025f, settings.customBoxHalfExtent[2]) * 2.0f
                };
            }

            return transform;
        }

        static void ApplyCustomCollisionTransform(MeshCollisionSettings& settings, const TransformState& transform)
        {
            settings.customBoxCenter = transform.position;
            settings.customShapeRotation =
            {
                NormalizeDegrees(transform.rotation[0]),
                NormalizeDegrees(transform.rotation[1]),
                NormalizeDegrees(transform.rotation[2])
            };

            if (settings.mode == MeshCollisionMode::CustomSphere)
            {
                settings.customSphereRadius = std::max({
                    std::abs(transform.scale[0]),
                    std::abs(transform.scale[1]),
                    std::abs(transform.scale[2]) }) * 0.5f;
            }
            else if (settings.mode == MeshCollisionMode::CustomCapsule)
            {
                settings.customCapsuleRadius = std::max(std::abs(transform.scale[0]), std::abs(transform.scale[2])) * 0.5f;
                settings.customCapsuleHalfHeight = std::max(0.0f, std::abs(transform.scale[1]) * 0.5f - settings.customCapsuleRadius);
            }
            else
            {
                settings.customBoxHalfExtent =
                {
                    std::max(0.025f, std::abs(transform.scale[0]) * 0.5f),
                    std::max(0.025f, std::abs(transform.scale[1]) * 0.5f),
                    std::max(0.025f, std::abs(transform.scale[2]) * 0.5f)
                };
            }
        }

        static const char* StaticMeshPreviewModeLabel(StaticMeshPreviewMode mode)
        {
            return mode == StaticMeshPreviewMode::Solid ? "Solid" : "Wireframe";
        }

        void FrameStaticMeshEditorCameraToBounds(const Bounds3f& bounds)
        {
            Vec3f center{};
            float radius = 1.5f;
            if (bounds.valid)
            {
                center =
                {
                    (bounds.min.x + bounds.max.x) * 0.5f,
                    (bounds.min.y + bounds.max.y) * 0.5f,
                    (bounds.min.z + bounds.max.z) * 0.5f
                };
                const Vec3f extent = bounds.max - bounds.min;
                radius = std::max(0.75f, std::sqrt(LengthSquared(extent)) * 0.5f);
            }

            staticMeshEditorCamera_.position = { center.x, center.y + radius * 0.18f, center.z - radius * 2.85f };
            staticMeshEditorCamera_.yawDegrees = 0.0f;
            staticMeshEditorCamera_.pitchDegrees = 0.0f;
        }

        void UpdateStaticMeshPreviewCamera(float deltaSeconds, bool previewHovered)
        {
            const bool windowFocused = GetForegroundWindow() == hwnd_;
            const bool rightMouseDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;

            if (!staticMeshPreviewCameraActive_)
            {
                if (!windowFocused || !previewHovered || !rightMouseDown || viewportCameraActive_)
                {
                    return;
                }

                staticMeshPreviewCameraActive_ = true;
                SetCapture(hwnd_);
                GetCursorPos(&staticMeshPreviewCameraAnchorScreen_);
            }

            if (!windowFocused || !rightMouseDown)
            {
                staticMeshPreviewCameraActive_ = false;
                if (GetCapture() == hwnd_)
                {
                    ReleaseCapture();
                }
                return;
            }

            POINT currentCursorScreen{};
            GetCursorPos(&currentCursorScreen);

            const float mouseDeltaX = static_cast<float>(currentCursorScreen.x - staticMeshPreviewCameraAnchorScreen_.x);
            const float mouseDeltaY = static_cast<float>(currentCursorScreen.y - staticMeshPreviewCameraAnchorScreen_.y);
            if (std::fabs(mouseDeltaX) > 0.0f || std::fabs(mouseDeltaY) > 0.0f)
            {
                staticMeshEditorCamera_.yawDegrees += mouseDeltaX * staticMeshEditorCamera_.lookSensitivity;
                staticMeshEditorCamera_.pitchDegrees = std::clamp(staticMeshEditorCamera_.pitchDegrees - mouseDeltaY * staticMeshEditorCamera_.lookSensitivity, -89.0f, 89.0f);
                SetCursorPos(staticMeshPreviewCameraAnchorScreen_.x, staticMeshPreviewCameraAnchorScreen_.y);
            }

            const bool fastMove = (GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0 || (GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0;
            const bool slowMove = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0 || (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0;
            float movementSpeed = staticMeshEditorCamera_.moveSpeed;
            if (fastMove)
            {
                movementSpeed *= 3.0f;
            }
            else if (slowMove)
            {
                movementSpeed *= 0.35f;
            }

            const Vec3f forward = GetCameraForward(staticMeshEditorCamera_.yawDegrees, staticMeshEditorCamera_.pitchDegrees);
            const Vec3f worldUp{ 0.0f, 1.0f, 0.0f };
            Vec3f right = Cross(worldUp, Vec3f{ forward.x, 0.0f, forward.z });
            if (LengthSquared(right) <= 0.000001f)
            {
                constexpr float kPi = 3.14159265358979323846f;
                const float yawRadians = staticMeshEditorCamera_.yawDegrees * kPi / 180.0f;
                right = Vec3f{ std::cos(yawRadians), 0.0f, -std::sin(yawRadians) };
            }
            right = Normalize(right);

            Vec3f movement{};
            if ((GetAsyncKeyState('W') & 0x8000) != 0) { movement += forward; }
            if ((GetAsyncKeyState('S') & 0x8000) != 0) { movement -= forward; }
            if ((GetAsyncKeyState('D') & 0x8000) != 0) { movement += right; }
            if ((GetAsyncKeyState('A') & 0x8000) != 0) { movement -= right; }
            if ((GetAsyncKeyState('E') & 0x8000) != 0) { movement += worldUp; }
            if ((GetAsyncKeyState('Q') & 0x8000) != 0) { movement -= worldUp; }

            if (LengthSquared(movement) > 0.0001f)
            {
                movement = Normalize(movement) * (movementSpeed * deltaSeconds);
                staticMeshEditorCamera_.position[0] += movement.x;
                staticMeshEditorCamera_.position[1] += movement.y;
                staticMeshEditorCamera_.position[2] += movement.z;
            }

            ImGui::SetMouseCursor(ImGuiMouseCursor_None);
        }

        void DrawStaticMeshPreviewPane(const std::string& relativePath, const StaticMeshAssetStats& stats, bool statsReady, float deltaSeconds)
        {
            ImGui::TextDisabled("Preview");
            ImGui::SameLine();
            if (ImGui::SmallButton(StaticMeshPreviewModeLabel(staticMeshPreviewMode_)))
            {
                staticMeshPreviewMode_ = staticMeshPreviewMode_ == StaticMeshPreviewMode::Solid
                    ? StaticMeshPreviewMode::Wireframe
                    : StaticMeshPreviewMode::Solid;
                MarkProjectDirty();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Frame"))
            {
                const StaticMeshPreviewData& framePreview = StaticMeshPreviewForAsset(relativePath);
                FrameStaticMeshEditorCameraToBounds(framePreview.bounds);
            }
            ImGui::Separator();

            ImVec2 previewSize = ImGui::GetContentRegionAvail();
            previewSize.y = std::max(260.0f, previewSize.y - 4.0f);
            const ImVec2 previewPos = ImGui::GetCursorScreenPos();
            ImGui::Dummy(previewSize);
            const ImVec2 previewMax(previewPos.x + previewSize.x, previewPos.y + previewSize.y);
            const bool previewHovered = ImGui::IsMouseHoveringRect(previewPos, previewMax, true);
            UpdateStaticMeshEditorGizmoHotkeys(previewHovered);
            UpdateStaticMeshPreviewCamera(deltaSeconds, previewHovered && !ImGuizmo::IsUsing() && !ImGuizmo::IsOver());

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(previewPos, previewMax, IM_COL32(7, 10, 14, 255), 6.0f);
            drawList->AddRect(previewPos, previewMax, IM_COL32(58, 76, 94, 255), 6.0f);

            const StaticMeshPreviewData& preview = StaticMeshPreviewForAsset(relativePath);
            if (!preview.loaded || !preview.bounds.valid)
            {
                const char* message = preview.error.empty() ? "No preview geometry loaded." : preview.error.c_str();
                drawList->AddText(ImVec2(previewPos.x + 16.0f, previewPos.y + 16.0f), IM_COL32(180, 192, 202, 255), message);
                return;
            }

            MeshCollisionSettings& collisionSettings = MeshCollisionSettingsForAsset(relativePath);
            const Vec3f cameraPosition{ staticMeshEditorCamera_.position[0], staticMeshEditorCamera_.position[1], staticMeshEditorCamera_.position[2] };
            const Vec3f cameraForward = GetCameraForward(staticMeshEditorCamera_.yawDegrees, staticMeshEditorCamera_.pitchDegrees);
            const Mat4f viewMatrix = LookAtLH(cameraPosition, cameraPosition + cameraForward, Vec3f{ 0.0f, 1.0f, 0.0f });
            const Mat4f projectionMatrix = PerspectiveFovLH(65.0f, std::max(0.001f, previewSize.x) / std::max(0.001f, previewSize.y), 0.02f, 1000.0f);
            const Mat4f viewProj = Multiply(projectionMatrix, viewMatrix);

            for (float t = 0.2f; t < 1.0f; t += 0.2f)
            {
                const float x = previewPos.x + previewSize.x * t;
                const float y = previewPos.y + previewSize.y * t;
                drawList->AddLine(ImVec2(x, previewPos.y), ImVec2(x, previewMax.y), IM_COL32(22, 30, 38, 255));
                drawList->AddLine(ImVec2(previewPos.x, y), ImVec2(previewMax.x, y), IM_COL32(22, 30, 38, 255));
            }

            auto project = [&](const Vec3f& point, ImVec2& out) -> bool
                {
                    return ProjectToViewport(point, viewProj, previewPos, previewSize, out);
                };

            if (staticMeshPreviewMode_ == StaticMeshPreviewMode::Solid && !preview.triangles.empty())
            {
                struct ProjectedTriangle
                {
                    ImVec2 p0{};
                    ImVec2 p1{};
                    ImVec2 p2{};
                    float depth = 0.0f;
                    float shade0 = 1.0f;
                    float shade1 = 1.0f;
                    float shade2 = 1.0f;
                };

                std::vector<ProjectedTriangle> projectedTriangles;
                projectedTriangles.reserve(preview.triangles.size());
                const Vec3f lightDir = Normalize(Vec3f{ -0.35f, 0.75f, -0.50f });
                auto shadeNormal = [&](const Vec3f& normal) -> float
                    {
                        const Vec3f normalizedNormal = Normalize(normal);
                        return 0.30f + std::max(0.0f, Dot(normalizedNormal, lightDir)) * 0.70f;
                    };
                for (const StaticMeshPreviewData::Triangle& triangle : preview.triangles)
                {
                    ImVec2 p0{};
                    ImVec2 p1{};
                    ImVec2 p2{};
                    if (!project(triangle.p0, p0) || !project(triangle.p1, p1) || !project(triangle.p2, p2))
                    {
                        continue;
                    }

                    const Vec4f viewP0 = TransformPoint(triangle.p0, viewMatrix);
                    const Vec4f viewP1 = TransformPoint(triangle.p1, viewMatrix);
                    const Vec4f viewP2 = TransformPoint(triangle.p2, viewMatrix);
                    projectedTriangles.push_back(ProjectedTriangle{
                        p0,
                        p1,
                        p2,
                        (viewP0.z + viewP1.z + viewP2.z) / 3.0f,
                        shadeNormal(triangle.n0),
                        shadeNormal(triangle.n1),
                        shadeNormal(triangle.n2) });
                }

                std::sort(projectedTriangles.begin(), projectedTriangles.end(), [](const ProjectedTriangle& left, const ProjectedTriangle& right)
                    {
                        return left.depth > right.depth;
                    });

                const ImDrawListFlags previousFlags = drawList->Flags;
                drawList->Flags &= ~ImDrawListFlags_AntiAliasedFill;
                const ImVec2 whitePixelUv = ImGui::GetFontTexUvWhitePixel();
                auto previewColor = [](float shade) -> ImU32
                    {
                        const int r = static_cast<int>(std::clamp(146.0f * shade + 22.0f, 0.0f, 255.0f));
                        const int g = static_cast<int>(std::clamp(151.0f * shade + 24.0f, 0.0f, 255.0f));
                        const int b = static_cast<int>(std::clamp(156.0f * shade + 28.0f, 0.0f, 255.0f));
                        return IM_COL32(r, g, b, 255);
                    };
                for (const ProjectedTriangle& triangle : projectedTriangles)
                {
                    drawList->PrimReserve(3, 3);
                    drawList->PrimVtx(triangle.p0, whitePixelUv, previewColor(triangle.shade0));
                    drawList->PrimVtx(triangle.p1, whitePixelUv, previewColor(triangle.shade1));
                    drawList->PrimVtx(triangle.p2, whitePixelUv, previewColor(triangle.shade2));
                }
                drawList->Flags = previousFlags;
            }
            else
            {
                for (const auto& edge : preview.edges)
                {
                    ImVec2 p0{};
                    ImVec2 p1{};
                    if (project(edge.first, p0) && project(edge.second, p1))
                    {
                        drawList->AddLine(p0, p1, IM_COL32(97, 205, 236, 190), 1.0f);
                    }
                }
            }

            auto drawLine3D = [&](const Vec3f& start, const Vec3f& end, ImU32 color, float thickness)
                {
                    ImVec2 p0{};
                    ImVec2 p1{};
                    if (project(start, p0) && project(end, p1))
                    {
                        drawList->AddLine(p0, p1, color, thickness);
                    }
                };

            auto drawBox = [&](const TransformState& transform, ImU32 color, float thickness)
                {
                    const Mat4f model = ComposeTransform(transform);
                    std::array<Vec3f, 8> corners{};
                    for (std::size_t index = 0; index < kUnitCubeCorners.size(); ++index)
                    {
                        corners[index] = ExtractPoint3(TransformPoint(kUnitCubeCorners[index], model));
                    }
                    for (const auto& edge : kCubeEdges)
                    {
                        drawLine3D(corners[edge[0]], corners[edge[1]], color, thickness);
                    }
                };

            auto drawSphere = [&](const TransformState& transform, ImU32 color, float thickness)
                {
                    const Mat4f model = ComposeTransform(transform);
                    constexpr int segments = 48;
                    auto pointOnCircle = [&](int axis, float angle) -> Vec3f
                        {
                            const float c = std::cos(angle) * 0.5f;
                            const float s = std::sin(angle) * 0.5f;
                            if (axis == 0) { return Vec3f{ 0.0f, c, s }; }
                            if (axis == 1) { return Vec3f{ c, 0.0f, s }; }
                            return Vec3f{ c, s, 0.0f };
                        };

                    for (int axis = 0; axis < 3; ++axis)
                    {
                        Vec3f previous = ExtractPoint3(TransformPoint(pointOnCircle(axis, 0.0f), model));
                        for (int segment = 1; segment <= segments; ++segment)
                        {
                            const float angle = (static_cast<float>(segment) / static_cast<float>(segments)) * 6.28318530718f;
                            const Vec3f current = ExtractPoint3(TransformPoint(pointOnCircle(axis, angle), model));
                            drawLine3D(previous, current, color, thickness);
                            previous = current;
                        }
                    }
                };

            auto drawCapsule = [&](const MeshCollisionSettings& settings, ImU32 color, float thickness)
                {
                    TransformState transform{};
                    transform.position = settings.customBoxCenter;
                    transform.rotation = settings.customShapeRotation;
                    transform.scale = { 1.0f, 1.0f, 1.0f };
                    const Mat4f model = ComposeTransform(transform);
                    const float radius = std::max(0.025f, settings.customCapsuleRadius);
                    const float halfHeight = std::max(0.0f, settings.customCapsuleHalfHeight);
                    constexpr int segments = 32;

                    auto tx = [&](const Vec3f& point)
                        {
                            return ExtractPoint3(TransformPoint(point, model));
                        };

                    for (int segment = 0; segment < segments; ++segment)
                    {
                        const float a0 = (static_cast<float>(segment) / static_cast<float>(segments)) * 6.28318530718f;
                        const float a1 = (static_cast<float>(segment + 1) / static_cast<float>(segments)) * 6.28318530718f;
                        drawLine3D(tx(Vec3f{ std::cos(a0) * radius, halfHeight, std::sin(a0) * radius }),
                            tx(Vec3f{ std::cos(a1) * radius, halfHeight, std::sin(a1) * radius }), color, thickness);
                        drawLine3D(tx(Vec3f{ std::cos(a0) * radius, -halfHeight, std::sin(a0) * radius }),
                            tx(Vec3f{ std::cos(a1) * radius, -halfHeight, std::sin(a1) * radius }), color, thickness);
                    }

                    for (int side = 0; side < 4; ++side)
                    {
                        const float angle = (static_cast<float>(side) / 4.0f) * 6.28318530718f;
                        drawLine3D(tx(Vec3f{ std::cos(angle) * radius, -halfHeight, std::sin(angle) * radius }),
                            tx(Vec3f{ std::cos(angle) * radius, halfHeight, std::sin(angle) * radius }), color, thickness);
                    }

                    const Vec3f topCenter = tx(Vec3f{ 0.0f, halfHeight, 0.0f });
                    const Vec3f bottomCenter = tx(Vec3f{ 0.0f, -halfHeight, 0.0f });
                    drawSphere(TransformState{ { topCenter.x, topCenter.y, topCenter.z }, settings.customShapeRotation, { radius * 2.0f, radius * 2.0f, radius * 2.0f } }, color, thickness);
                    drawSphere(TransformState{ { bottomCenter.x, bottomCenter.y, bottomCenter.z }, settings.customShapeRotation, { radius * 2.0f, radius * 2.0f, radius * 2.0f } }, color, thickness);
                };

            ImU32 collisionTextColor = IM_COL32(154, 168, 180, 255);
            if (collisionSettings.mode == MeshCollisionMode::SimpleBox)
            {
                const Bounds3f& meshBounds = statsReady && stats.localBounds.valid ? stats.localBounds : preview.bounds;
                TransformState boundsTransform{};
                boundsTransform.position =
                {
                    (meshBounds.min.x + meshBounds.max.x) * 0.5f,
                    (meshBounds.min.y + meshBounds.max.y) * 0.5f,
                    (meshBounds.min.z + meshBounds.max.z) * 0.5f
                };
                boundsTransform.scale =
                {
                    std::max(0.05f, meshBounds.max.x - meshBounds.min.x),
                    std::max(0.05f, meshBounds.max.y - meshBounds.min.y),
                    std::max(0.05f, meshBounds.max.z - meshBounds.min.z)
                };
                drawBox(boundsTransform, IM_COL32(86, 235, 158, 245), 2.5f);
                collisionTextColor = IM_COL32(130, 245, 182, 255);
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomBox)
            {
                drawBox(CustomCollisionTransform(collisionSettings), IM_COL32(255, 146, 74, 245), 2.5f);
                collisionTextColor = IM_COL32(255, 176, 112, 255);
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomSphere)
            {
                drawSphere(CustomCollisionTransform(collisionSettings), IM_COL32(255, 146, 74, 245), 2.5f);
                collisionTextColor = IM_COL32(255, 176, 112, 255);
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomCapsule)
            {
                drawCapsule(collisionSettings, IM_COL32(255, 146, 74, 245), 2.5f);
                collisionTextColor = IM_COL32(255, 176, 112, 255);
            }
            else if (collisionSettings.mode == MeshCollisionMode::ComplexMesh
                && staticMeshPreviewMode_ == StaticMeshPreviewMode::Wireframe)
            {
                for (const auto& edge : preview.edges)
                {
                    ImVec2 p0{};
                    ImVec2 p1{};
                    if (project(edge.first, p0) && project(edge.second, p1))
                    {
                        drawList->AddLine(p0, p1, IM_COL32(82, 240, 146, 210), 1.8f);
                    }
                }
                collisionTextColor = IM_COL32(130, 245, 182, 255);
            }

            bool collisionChanged = false;
            const bool canSubmitStaticMeshGizmo = previewHovered || staticMeshEditorGizmoActive_;
            if (canSubmitStaticMeshGizmo && IsCustomCollisionMode(collisionSettings.mode))
            {
                const MeshCollisionSettings settingsBeforeGizmo = collisionSettings;
                float view[16]{};
                float projection[16]{};
                float model[16]{};
                ToColumnMajorMatrix(viewMatrix, view);
                ToColumnMajorMatrix(projectionMatrix, projection);
                ToColumnMajorMatrix(ComposeTransform(CustomCollisionTransform(collisionSettings)), model);

                ImGuizmo::SetOrthographic(false);
                ImGuizmo::SetDrawlist(drawList);
                ImGuizmo::SetRect(previewPos.x, previewPos.y, previewSize.x, previewSize.y);
                ImGuizmo::Enable(true);
                ImGuizmo::AllowAxisFlip(false);
                ImGuizmo::PushID("StaticMeshEditorGizmo");
                ImGuizmo::PushID(relativePath.c_str());
                ImGuizmo::Manipulate(view, projection, CurrentImGuizmoOperation(), ImGuizmo::LOCAL, model);
                if (ImGuizmo::IsUsing())
                {
                    staticMeshEditorGizmoActive_ = true;
                    BeginStaticMeshEditorEditTransaction(relativePath, settingsBeforeGizmo);
                    ApplyCustomCollisionTransform(collisionSettings, TransformFromColumnMajorMatrix(model));
                    collisionChanged = true;
                }
                else
                {
                    staticMeshEditorGizmoActive_ = false;
                }
                ImGuizmo::PopID();
                ImGuizmo::PopID();
            }
            else
            {
                staticMeshEditorGizmoActive_ = false;
            }

            if (collisionChanged)
            {
                SaveMeshCollisionSettings(relativePath, collisionSettings);
                RebuildPhysicsBodiesIfPlaying();
                MarkProjectDirty();
            }

            char label[160];
            std::snprintf(label, sizeof(label), "%llu tris  |  %llu verts",
                static_cast<unsigned long long>(stats.triangleCount),
                static_cast<unsigned long long>(stats.vertexCount));
            drawList->AddText(ImVec2(previewPos.x + 14.0f, previewPos.y + 12.0f), IM_COL32(224, 232, 238, 255), label);

            char collisionLabel[160];
            std::snprintf(collisionLabel, sizeof(collisionLabel), "Collision: %s", MeshCollisionModeLabel(collisionSettings.mode));
            drawList->AddText(ImVec2(previewPos.x + 14.0f, previewMax.y - 28.0f), collisionTextColor, collisionLabel);
        }

        void DrawStaticMeshDetailsPane(const std::string& relativePath, const StaticMeshAssetStats& stats, bool statsReady)
        {
            ImGui::TextDisabled("Details");
            ImGui::Separator();

            if (statsReady)
            {
                ImGui::Text("Triangles: %llu", static_cast<unsigned long long>(stats.triangleCount));
                ImGui::Text("Vertices: %llu", static_cast<unsigned long long>(stats.vertexCount));
                ImGui::Text("Submeshes: %zu", stats.submeshCount);
                if (stats.localBounds.valid)
                {
                    ImGui::Text("Bounds Min: %.3f, %.3f, %.3f", stats.localBounds.min.x, stats.localBounds.min.y, stats.localBounds.min.z);
                    ImGui::Text("Bounds Max: %.3f, %.3f, %.3f", stats.localBounds.max.x, stats.localBounds.max.y, stats.localBounds.max.z);
                }
            }
            else
            {
                ImGui::TextDisabled("Mesh stats are not loaded yet.");
                if (!stats.error.empty())
                {
                    ImGui::TextWrapped("%s", stats.error.c_str());
                }
            }

            MeshCollisionSettings& collisionSettings = MeshCollisionSettingsForAsset(relativePath);
            const MeshCollisionSettings settingsBeforeEdit = collisionSettings;
            bool settingsChanged = false;

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextDisabled("Defaults");
            settingsChanged = DrawShaderPathSelector(collisionSettings.defaultShaderPath, "Default Shader", "##StaticMeshDefaultShader", false) || settingsChanged;
            ImGui::TextUnformatted("Default Scale");
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::DragFloat3("##StaticMeshDefaultScale", collisionSettings.defaultScale.data(), 0.02f, 0.05f, 100.0f, "%.2f"))
            {
                for (float& scale : collisionSettings.defaultScale)
                {
                    scale = std::max(0.05f, scale);
                }
                settingsChanged = true;
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextDisabled("Scene");
            if (ImGui::Button("Add Instance To Scene"))
            {
                AddStaticMeshNode(relativePath);
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextDisabled("Collision");
            bool collisionChanged = false;

            auto setCollisionMode = [&](MeshCollisionMode mode)
                {
                    if (collisionSettings.mode != mode)
                    {
                        collisionSettings.mode = mode;
                        collisionChanged = true;
                    }
                };

            if (ImGui::Button("No Collision"))
            {
                setCollisionMode(MeshCollisionMode::None);
            }
            ImGui::SameLine();
            if (ImGui::Button("Simple Bounds"))
            {
                setCollisionMode(MeshCollisionMode::SimpleBox);
            }
            if (ImGui::Button("Custom Box"))
            {
                setCollisionMode(MeshCollisionMode::CustomBox);
            }
            ImGui::SameLine();
            if (ImGui::Button("Custom Sphere"))
            {
                setCollisionMode(MeshCollisionMode::CustomSphere);
            }
            if (ImGui::Button("Custom Capsule"))
            {
                setCollisionMode(MeshCollisionMode::CustomCapsule);
            }
            ImGui::SameLine();
            if (ImGui::Button("Complex Mesh"))
            {
                setCollisionMode(MeshCollisionMode::ComplexMesh);
            }

            if (ImGui::BeginCombo("Collision Mode", MeshCollisionModeLabel(collisionSettings.mode)))
            {
                for (int option = 0; option <= 5; ++option)
                {
                    const MeshCollisionMode mode = static_cast<MeshCollisionMode>(option);
                    const bool selected = collisionSettings.mode == mode;
                    if (ImGui::Selectable(MeshCollisionModeLabel(mode), selected))
                    {
                        collisionSettings.mode = mode;
                        collisionChanged = true;
                    }
                    if (selected)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            if (statsReady && stats.localBounds.valid && ImGui::Button("Copy Mesh Bounds To Custom Box"))
            {
                collisionSettings.mode = MeshCollisionMode::CustomBox;
                collisionSettings.customBoxCenter =
                {
                    (stats.localBounds.min.x + stats.localBounds.max.x) * 0.5f,
                    (stats.localBounds.min.y + stats.localBounds.max.y) * 0.5f,
                    (stats.localBounds.min.z + stats.localBounds.max.z) * 0.5f
                };
                collisionSettings.customBoxHalfExtent =
                {
                    std::max(0.025f, (stats.localBounds.max.x - stats.localBounds.min.x) * 0.5f),
                    std::max(0.025f, (stats.localBounds.max.y - stats.localBounds.min.y) * 0.5f),
                    std::max(0.025f, (stats.localBounds.max.z - stats.localBounds.min.z) * 0.5f)
                };
                collisionChanged = true;
            }

            if (IsCustomCollisionMode(collisionSettings.mode))
            {
                ImGui::TextUnformatted("Custom Shape Center Offset");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat3("##CustomShapeCenter", collisionSettings.customBoxCenter.data(), 0.025f, -10000.0f, 10000.0f, "%.3f"))
                {
                    collisionChanged = true;
                }

                ImGui::TextUnformatted("Custom Shape Rotation");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat3("##CustomShapeRotation", collisionSettings.customShapeRotation.data(), 0.25f, -360.0f, 360.0f, "%.1f deg"))
                {
                    collisionChanged = true;
                }
            }

            if (collisionSettings.mode == MeshCollisionMode::CustomBox)
            {
                ImGui::TextUnformatted("Custom Box Half Extent");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat3("##CustomBoxHalfExtent", collisionSettings.customBoxHalfExtent.data(), 0.025f, 0.025f, 10000.0f, "%.3f"))
                {
                    for (float& extent : collisionSettings.customBoxHalfExtent)
                    {
                        extent = std::max(0.025f, extent);
                    }
                    collisionChanged = true;
                }

                if (ImGui::Button("Reset Custom Box"))
                {
                    collisionSettings.customBoxCenter = { 0.0f, 0.0f, 0.0f };
                    collisionSettings.customBoxHalfExtent = { 0.5f, 0.5f, 0.5f };
                    collisionChanged = true;
                }
                ImGui::SameLine();
                if (statsReady && stats.localBounds.valid && ImGui::Button("Fit To Mesh Bounds"))
                {
                    collisionSettings.customBoxCenter =
                    {
                        (stats.localBounds.min.x + stats.localBounds.max.x) * 0.5f,
                        (stats.localBounds.min.y + stats.localBounds.max.y) * 0.5f,
                        (stats.localBounds.min.z + stats.localBounds.max.z) * 0.5f
                    };
                    collisionSettings.customBoxHalfExtent =
                    {
                        std::max(0.025f, (stats.localBounds.max.x - stats.localBounds.min.x) * 0.5f),
                        std::max(0.025f, (stats.localBounds.max.y - stats.localBounds.min.y) * 0.5f),
                        std::max(0.025f, (stats.localBounds.max.z - stats.localBounds.min.z) * 0.5f)
                    };
                    collisionChanged = true;
                }
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomSphere)
            {
                ImGui::TextUnformatted("Custom Sphere Radius");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat("##CustomSphereRadius", &collisionSettings.customSphereRadius, 0.025f, 0.025f, 10000.0f, "%.3f"))
                {
                    collisionSettings.customSphereRadius = std::max(0.025f, collisionSettings.customSphereRadius);
                    collisionChanged = true;
                }
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomCapsule)
            {
                ImGui::TextUnformatted("Custom Capsule Radius");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat("##CustomCapsuleRadius", &collisionSettings.customCapsuleRadius, 0.025f, 0.025f, 10000.0f, "%.3f"))
                {
                    collisionSettings.customCapsuleRadius = std::max(0.025f, collisionSettings.customCapsuleRadius);
                    collisionChanged = true;
                }

                ImGui::TextUnformatted("Custom Capsule Half Height");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat("##CustomCapsuleHalfHeight", &collisionSettings.customCapsuleHalfHeight, 0.025f, 0.0f, 10000.0f, "%.3f"))
                {
                    collisionSettings.customCapsuleHalfHeight = std::max(0.0f, collisionSettings.customCapsuleHalfHeight);
                    collisionChanged = true;
                }
            }

            if (collisionSettings.mode == MeshCollisionMode::ComplexMesh)
            {
                ImGui::TextWrapped("Complex mesh collision is used for static mesh instances. Simulated instances fall back to box collision because Jolt mesh shapes must be static.");
            }
            else if (collisionSettings.mode == MeshCollisionMode::None)
            {
                ImGui::TextWrapped("Instances of this mesh create no physics collision body until you choose a collision mode for the mesh asset.");
            }
            else if (collisionSettings.mode == MeshCollisionMode::SimpleBox)
            {
                ImGui::TextWrapped("Simple bounds uses the imported mesh bounds and follows instance transform scale.");
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomBox)
            {
                ImGui::TextWrapped("Custom boxes use the center offset and half extent above, then scale with each placed instance.");
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomSphere)
            {
                ImGui::TextWrapped("Custom spheres use the center, rotation, and radius above, then scale with each placed instance.");
            }
            else if (collisionSettings.mode == MeshCollisionMode::CustomCapsule)
            {
                ImGui::TextWrapped("Custom capsules use the center, rotation, radius, and half height above, then scale with each placed instance.");
            }

            if (collisionChanged || settingsChanged)
            {
                BeginStaticMeshEditorEditTransaction(relativePath, settingsBeforeEdit);
                SaveMeshCollisionSettings(relativePath, collisionSettings);
                if (collisionChanged)
                {
                    RebuildPhysicsBodiesIfPlaying();
                }
                MarkProjectDirty();
            }
        }

        void DrawStaticMeshEditorWindow(float deltaSeconds)
        {
            if (!staticMeshEditorOpen_)
            {
                return;
            }

            if (viewportDockId_ != 0)
            {
                ImGui::SetNextWindowDockID(viewportDockId_, ImGuiCond_FirstUseEver);
            }

            bool open = staticMeshEditorOpen_;
            const bool visible = ImGui::Begin("Static Mesh Editor", &open);
            staticMeshEditorOpen_ = open;
            if (!staticMeshEditorOpen_ || !visible)
            {
                staticMeshPreviewCameraActive_ = false;
                staticMeshEditorGizmoActive_ = false;
                if (GetCapture() == hwnd_)
                {
                    ReleaseCapture();
                }
                ImGui::End();
                return;
            }

            if (staticMeshEditorAssetPath_.empty())
            {
                ImGui::TextDisabled("No static mesh asset open.");
                ImGui::End();
                return;
            }

            const std::filesystem::path assetPath(staticMeshEditorAssetPath_);
            ImGui::TextDisabled("Static Mesh");
            ImGui::Separator();
            ImGui::Text("Asset: %s", assetPath.filename().generic_string().c_str());
            ImGui::TextDisabled("%s", staticMeshEditorAssetPath_.c_str());
            ImGui::Spacing();

            StaticMeshAssetStats stats{};
            const bool statsReady = renderer_.TryGetStaticMeshStats(currentProject_.ContentPath(), staticMeshEditorAssetPath_, stats);
            const float availableWidth = ImGui::GetContentRegionAvail().x;
            const float detailsWidth = std::clamp(availableWidth * 0.34f, 320.0f, 460.0f);
            const float previewWidth = std::max(240.0f, availableWidth - detailsWidth - ImGui::GetStyle().ItemSpacing.x);
            const float paneHeight = std::max(360.0f, ImGui::GetContentRegionAvail().y);

            ImGui::BeginChild("##StaticMeshPreviewPane", ImVec2(previewWidth, paneHeight), true);
            DrawStaticMeshPreviewPane(staticMeshEditorAssetPath_, stats, statsReady, deltaSeconds);
            ImGui::EndChild();

            ImGui::SameLine();
            ImGui::BeginChild("##StaticMeshDetailsPane", ImVec2(0.0f, paneHeight), true);
            DrawStaticMeshDetailsPane(staticMeshEditorAssetPath_, stats, statsReady);
            ImGui::EndChild();

            ImGui::End();
        }

        void DrawContentDrawer(const ImVec2& pos, const ImVec2& size)
        {
            const float animatedHeight = size.y;

            ImGui::SetNextWindowPos(pos);
            ImGui::SetNextWindowSize(ImVec2(size.x, animatedHeight));

            constexpr ImGuiWindowFlags drawerFlags =
                ImGuiWindowFlags_NoTitleBar |
                ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove |
                ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoBringToFrontOnFocus |
                ImGuiWindowFlags_NoNavFocus |
                ImGuiWindowFlags_NoDocking |
                ImGuiWindowFlags_NoScrollbar |
                ImGuiWindowFlags_NoScrollWithMouse;

            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
            ImGui::Begin("##ContentDrawer", nullptr, drawerFlags);
            ImGui::PopStyleVar(2);

            ImGui::TextUnformatted("Content Drawer");
            ImGui::SameLine();
            ImGui::TextDisabled("Ctrl+Space");
            ImGui::SameLine();
            ImGui::TextDisabled(contentDrawerOpen_ ? "Open" : "Closed");
            ImGui::SameLine();
            ImGui::TextDisabled("|");
            ImGui::SameLine();
            const std::string rootLabel = assetDatabase_.Root().empty()
                ? std::string("<unset>")
                : assetDatabase_.Root().generic_string();
            ImGui::TextDisabled("Root: %s", rootLabel.c_str());
            ImGui::Separator();

            if (contentDrawerAnimation_ > 0.35f)
            {
                ImGui::PushItemWidth(-1.0f);
                if (ImGui::InputTextWithHint("##ContentSearch", "Search content", contentSearch_.data(), contentSearch_.size()))
                {
                    MarkProjectDirty();
                }
                ImGui::PopItemWidth();

                const std::size_t entryCount = assetDatabase_.EntryCount();
                const bool hasSelection = selectedContentItem_ < static_cast<int>(entryCount);
                if (!hasSelection && entryCount > 0)
                {
                    selectedContentItem_ = 0;
                }

                if (ImGui::BeginChild("##ContentBrowser", ImVec2(0.0f, 0.0f), false))
                {
                    const std::string drawerRootLabel = assetDatabase_.Root().empty()
                        ? std::string("<unset>")
                        : assetDatabase_.Root().generic_string();
                    ImGui::TextDisabled("Asset Browser");
                    ImGui::SameLine();
                    ImGui::TextDisabled("|");
                    ImGui::SameLine();
                    ImGui::TextDisabled("Root: %s", drawerRootLabel.c_str());
                    ImGui::Separator();

                    const std::filesystem::path contentRoot = currentProject_.ContentPath();
                    std::filesystem::path currentFolderPath = CurrentContentFolderPath();
                    std::error_code folderEc;
                    if (!contentRoot.empty()
                        && (!std::filesystem::exists(currentFolderPath, folderEc) || !std::filesystem::is_directory(currentFolderPath, folderEc)))
                    {
                        contentFolder_.clear();
                        currentFolderPath = currentProject_.ContentPath();
                    }

                    if (ImGui::Button("Refresh"))
                    {
                        assetDatabase_.Refresh();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Import..."))
                    {
                        ImportFilesIntoProject();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("New Folder"))
                    {
                        OpenCreateFolderPopup();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Create Shader"))
                    {
                        OpenCreateShaderPopup();
                    }
                    ImGui::SameLine();
                    ImGui::TextDisabled("Assets: %zu", entryCount);
                    ImGui::SameLine();
                    ImGui::TextDisabled("|");
                    ImGui::SameLine();
                    ImGui::TextDisabled("Pending: %llu", static_cast<unsigned long long>(assetDatabase_.PendingLoads()));
                    ImGui::SameLine();
                    ImGui::TextDisabled("|");
                    ImGui::SameLine();
                    ImGui::TextDisabled("Right-click empty space for import or folder creation.");
                    ImGui::SameLine();
                    ImGui::TextDisabled("|");
                    ImGui::SameLine();
                    ImGui::TextDisabled("Create shaders here, then assign them in a mesh inspector.");

                    ImGui::Spacing();
                    if (!contentFolder_.empty())
                    {
                        if (ImGui::Button("Up"))
                        {
                            std::filesystem::path parent = std::filesystem::path(contentFolder_).parent_path();
                            SetContentFolder(parent.generic_string());
                        }
                        ImGui::SameLine();
                    }
                    ImGui::TextDisabled("Folder: /%s", contentFolder_.empty() ? "" : contentFolder_.c_str());
                    ImGui::Spacing();

                    visibleContentFolders_.clear();
                    visibleContentAssets_.clear();
                    visibleContentAssets_.reserve(entryCount);
                    const std::string queryTextLower = ToLowerAsciiCopy(contentSearch_.data());
                    if (!currentFolderPath.empty() && std::filesystem::exists(currentFolderPath, folderEc) && std::filesystem::is_directory(currentFolderPath, folderEc))
                    {
                        for (std::filesystem::directory_iterator it(currentFolderPath, std::filesystem::directory_options::skip_permission_denied, folderEc), end;
                            it != end && !folderEc;
                            it.increment(folderEc))
                        {
                            const std::filesystem::directory_entry& entry = *it;
                            if (!entry.is_directory(folderEc) || folderEc)
                            {
                                folderEc.clear();
                                continue;
                            }

                            const std::string folderName = entry.path().filename().generic_string();
                            const std::string relativeFolder = entry.path().lexically_relative(contentRoot).generic_string();
                            const std::string folderSearchKey = ToLowerAsciiCopy(folderName + "\n" + relativeFolder + "\nFolder");
                            if (!queryTextLower.empty() && folderSearchKey.find(queryTextLower) == std::string::npos)
                            {
                                continue;
                            }

                            visibleContentFolders_.emplace_back(relativeFolder, folderName);
                        }
                    }

                    std::sort(visibleContentFolders_.begin(), visibleContentFolders_.end(), [](const auto& left, const auto& right)
                        {
                            return ToLowerAsciiCopy(left.second) < ToLowerAsciiCopy(right.second);
                        });

                    assetDatabase_.VisitEntries([&](const Neo::Core::AssetRecord& asset, std::size_t index)
                        {
                            if (!MatchesContentCategory(asset, contentCategory_))
                            {
                                return;
                            }

                            const std::filesystem::path assetRelativePath(asset.relativePath);
                            const std::string assetParent = assetRelativePath.parent_path().generic_string();
                            if (assetParent != contentFolder_)
                            {
                                return;
                            }

                            if (!queryTextLower.empty() && asset.searchKeyLower.find(queryTextLower) == std::string::npos)
                            {
                                return;
                            }

                            visibleContentAssets_.emplace_back(index, asset);
                        });

                    ImGui::BeginChild("##ContentSplit", ImVec2(0.0f, 0.0f), false);

                    ImGui::BeginChild("##ContentFilters", ImVec2(180.0f, 0.0f), true);
                    ImGui::TextDisabled("Categories");
                    ImGui::Separator();
                    auto categoryButton = [&](const char* label, ContentCategory category)
                        {
                            const bool selected = contentCategory_ == category;
                            if (ImGui::Selectable(label, selected))
                            {
                                contentCategory_ = category;
                            }
                        };

                    categoryButton("All", ContentCategory::All);
                    categoryButton("Meshes", ContentCategory::Meshes);
                    categoryButton("Textures", ContentCategory::Textures);
                    categoryButton("Audio", ContentCategory::Audio);
                    categoryButton("Data", ContentCategory::Data);
                    categoryButton("Materials", ContentCategory::Materials);
                    categoryButton("Other", ContentCategory::Other);

                    ImGui::Spacing();
                    ImGui::Separator();
                    ImGui::TextDisabled("View");
                    ImGui::TextWrapped("Cards on the right show file name, type, size, and status.");
                    ImGui::TextWrapped("Import copies files into the current project's Content folder.");
                    ImGui::EndChild();

                    ImGui::SameLine();

                    ImGui::BeginChild("##ContentGrid", ImVec2(0.0f, 0.0f), true);
                    ImGui::TextDisabled("Assets");
                    ImGui::SameLine();
                    ImGui::TextDisabled("(%zu visible)", visibleContentFolders_.size() + visibleContentAssets_.size());
                    ImGui::Separator();

                    const float cardWidth = 220.0f;
                    const float cardHeight = 104.0f;
                    const float cardSpacing = 12.0f;
                    const float gridWidth = ImGui::GetContentRegionAvail().x;
                    const int columns = std::max(1, static_cast<int>((gridWidth + cardSpacing) / (cardWidth + cardSpacing)));

                    if (ImGui::BeginPopupContextWindow("##ContentGridContext", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
                    {
                        if (ImGui::MenuItem("Import Files..."))
                        {
                            ImportFilesIntoProject();
                        }
                        if (ImGui::MenuItem("Create Folder"))
                        {
                            OpenCreateFolderPopup();
                        }
                        if (ImGui::MenuItem("Create Shader"))
                        {
                            OpenCreateShaderPopup();
                        }
                        if (ImGui::MenuItem("Refresh"))
                        {
                            assetDatabase_.Refresh();
                        }
                        ImGui::EndPopup();
                    }

                    DrawCreateFolderPopup();
                    DrawCreateShaderPopup();

                    if (visibleContentFolders_.empty() && visibleContentAssets_.empty())
                    {
                        ImGui::Spacing();
                        ImGui::TextDisabled("No assets found in this category.");
                        ImGui::TextWrapped("Right-click here or press Import to copy files into the project.");
                    }
                    else
                    {
                        ImDrawList* drawList = ImGui::GetWindowDrawList();
                        const ImU32 cardFill = IM_COL32(14, 19, 26, 255);
                        const ImU32 cardHover = IM_COL32(20, 29, 40, 255);
                        const ImU32 cardSelected = IM_COL32(34, 58, 76, 255);
                        const ImU32 cardBorder = IM_COL32(70, 90, 110, 255);
                        const ImU32 accent = IM_COL32(82, 192, 230, 255);
                        const ImU32 text = IM_COL32(230, 236, 242, 255);
                        const ImU32 subtle = IM_COL32(144, 159, 170, 255);

                        for (std::size_t i = 0; i < visibleContentFolders_.size(); ++i)
                        {
                            const std::string& relativeFolder = visibleContentFolders_[i].first;
                            const std::string& folderName = visibleContentFolders_[i].second;

                            if (i % static_cast<std::size_t>(columns) != 0)
                            {
                                ImGui::SameLine(0.0f, cardSpacing);
                            }

                            ImGui::PushID(("folder:" + relativeFolder).c_str());
                            ImGui::InvisibleButton("##FolderCard", ImVec2(cardWidth, cardHeight));
                            const bool hovered = ImGui::IsItemHovered();
                            const bool doubleClicked = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && hovered;
                            const ImVec2 min = ImGui::GetItemRectMin();
                            const ImVec2 max = ImGui::GetItemRectMax();

                            drawList->AddRectFilled(min, max, hovered ? cardHover : cardFill, 8.0f);
                            drawList->AddRect(min, max, cardBorder, 8.0f, 0, 1.0f);
                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 10.0f), accent, folderName.c_str());
                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 34.0f), text, "Folder | Open");
                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 52.0f), subtle, "Double-click to enter");
                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 70.0f), subtle, relativeFolder.c_str());

                            if (hovered)
                            {
                                ImGui::SetTooltip("%s", relativeFolder.c_str());
                            }
                            if (doubleClicked)
                            {
                                SetContentFolder(relativeFolder);
                            }

                            ImGui::PopID();
                        }

                        for (std::size_t i = 0; i < visibleContentAssets_.size(); ++i)
                        {
                            const std::size_t layoutIndex = visibleContentFolders_.size() + i;
                            const std::size_t index = visibleContentAssets_[i].first;
                            const Neo::Core::AssetRecord& asset = visibleContentAssets_[i].second;

                            if (layoutIndex % static_cast<std::size_t>(columns) != 0)
                            {
                                ImGui::SameLine(0.0f, cardSpacing);
                            }

                            ImGui::PushID(static_cast<int>(index));
                            ImGui::InvisibleButton("##AssetCard", ImVec2(cardWidth, cardHeight));
                            const bool hovered = ImGui::IsItemHovered();
                            const bool clicked = ImGui::IsItemClicked();
                            const bool doubleClicked = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && hovered;
                            const bool selected = selectedContentItem_ == static_cast<int>(index);
                            const ImVec2 min = ImGui::GetItemRectMin();
                            const ImVec2 max = ImGui::GetItemRectMax();

                            const ImU32 fill = selected ? cardSelected : (hovered ? cardHover : cardFill);
                            drawList->AddRectFilled(min, max, fill, 8.0f);
                            drawList->AddRect(min, max, cardBorder, 8.0f, 0, 1.0f);
                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 10.0f), accent, asset.fileName.c_str());

                            char detailsBuffer[256];
                            std::snprintf(detailsBuffer, sizeof(detailsBuffer), "%s | %s", asset.type.c_str(), asset.status.c_str());
                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 34.0f), text, detailsBuffer);

                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 52.0f), subtle, asset.sizeLabel.c_str());
                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 70.0f), subtle, asset.relativePath.c_str());

                            if (hovered)
                            {
                                ImGui::SetTooltip("%s", asset.relativePath.c_str());
                            }
                            if (clicked)
                            {
                                selectedContentItem_ = static_cast<int>(index);
                                MarkProjectDirty();
                            }
                            if (asset.type == "Mesh" && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
                            {
                                ImGui::SetDragDropPayload("NEO_MESH_ASSET", asset.relativePath.c_str(), asset.relativePath.size() + 1);
                                ImGui::Text("Add %s", asset.fileName.c_str());
                                ImGui::TextDisabled("%s", asset.relativePath.c_str());
                                ImGui::EndDragDropSource();
                            }
                            if (doubleClicked && asset.type == "Mesh")
                            {
                                OpenStaticMeshEditor(asset.relativePath);
                            }
                            if (ImGui::BeginPopupContextItem("##AssetContext"))
                            {
                                if (asset.type == "Mesh")
                                {
                                    if (ImGui::MenuItem("Open Static Mesh Editor"))
                                    {
                                        OpenStaticMeshEditor(asset.relativePath);
                                    }
                                    if (ImGui::MenuItem("Add Instance To Scene"))
                                    {
                                        AddStaticMeshNode(asset.relativePath);
                                    }
                                }
                                else if (asset.type == "Source Mesh")
                                {
                                    if (ImGui::MenuItem("Convert To .neo-mesh"))
                                    {
                                        QueueMeshNativeConversion(asset.path);
                                    }
                                    if (ImGui::MenuItem("Export Source Mesh..."))
                                    {
                                        ExportAssetToFolder(asset);
                                    }
                                }
                                else
                                {
                                    if (ImGui::MenuItem("Export Asset..."))
                                    {
                                        ExportAssetToFolder(asset);
                                    }
                                }

                                if (asset.type == "Mesh")
                                {
                                    ImGui::Separator();
                                    if (ImGui::MenuItem("Export Native Mesh..."))
                                    {
                                        ExportAssetToFolder(asset);
                                    }
                                }
                                ImGui::EndPopup();
                            }

                            ImGui::PopID();
                        }
                    }

                    ImGui::EndChild();
                    ImGui::EndChild();

                    ImGui::Separator();
                    ImGui::TextDisabled("This drawer now acts as the project asset browser and import entry point.");
                }
                ImGui::EndChild();
            }
            else
            {
                ImGui::TextDisabled("Press Ctrl+Space to open the content drawer.");
            }

            ImGui::End();
        }

        LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
        {
            if (renderer_.HandleMessage(hwnd, message, wParam, lParam))
            {
                return 1;
            }

            switch (message)
            {
            case WM_SIZE:
                if (wParam != SIZE_MINIMIZED)
                {
                    clientWidth_ = LOWORD(lParam);
                    clientHeight_ = HIWORD(lParam);
                    renderer_.HandleResize(clientWidth_, clientHeight_);
                }
                return 0;

            case WM_PAINT:
            {
                PAINTSTRUCT ps{};
                BeginPaint(hwnd, &ps);
                EndPaint(hwnd, &ps);
            }
            return 0;

            case WM_DESTROY:
                PostQuitMessage(0);
                return 0;

            default:
                return DefWindowProc(hwnd, message, wParam, lParam);
            }
        }

        static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
        {
            EngineAppImpl* app = nullptr;

            if (message == WM_NCCREATE)
            {
                auto* createParams = reinterpret_cast<CREATESTRUCTW*>(lParam);
                app = static_cast<EngineAppImpl*>(createParams->lpCreateParams);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
                app->hwnd_ = hwnd;
            }
            else
            {
                app = reinterpret_cast<EngineAppImpl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            }

            if (app != nullptr)
            {
                return app->HandleMessage(hwnd, message, wParam, lParam);
            }

            return DefWindowProc(hwnd, message, wParam, lParam);
        }

        struct CachedSelectionOutline
        {
            std::string assetPath{};
            TransformState transform{};
            std::array<float, 3> cameraPosition{};
            float cameraYaw = 0.0f;
            float cameraPitch = 0.0f;
            ImVec2 canvasPos{};
            ImVec2 canvasSize{};
            std::vector<ImVec2> hull{};
            bool valid = false;
        };

        HWND hwnd_ = nullptr;
        UINT clientWidth_ = 1280;
        UINT clientHeight_ = 720;
        bool showDemoWindow_ = false;
        bool shutDown_ = false;
        AppMode mode_ = AppMode::Launcher;
        bool projectLoadActive_ = false;
        float projectLoadElapsed_ = 0.0f;
        float projectLoadStageTime_ = 0.0f;
        float projectLoadProgress_ = 0.0f;
        std::string projectLoadMessage_ = {};
        std::size_t projectLoadStage_ = 0;
        std::size_t projectLoadShaderCompileCount_ = 0;
        bool contentDrawerOpen_ = false;
        bool projectDirty_ = false;
        ViewportMode viewportMode_ = ViewportMode::Edit;
        GizmoMode gizmoMode_ = GizmoMode::Translate;
        bool viewportCameraActive_ = false;
        POINT viewportCameraAnchorScreen_{};
        bool simulationPaused_ = false;
        float contentDrawerAnimation_ = 0.0f;
        float rightSidebarWidth_ = 430.0f;
        float inspectorHeight_ = 280.0f;
        StatsDisplayMode statsDisplayMode_ = StatsDisplayMode::Fps;
        float smoothedFrameMs_ = 0.0f;
        float smoothedFrameFps_ = 0.0f;
        std::vector<ImVec2> selectionOutlineProjectedScratch_{};
        std::vector<ImVec2> selectionOutlineHullScratch_{};
        std::vector<CachedSelectionOutline> selectionOutlineCache_{};
        bool dockLayoutInitialized_ = false;
        ImGuiID viewportDockId_ = 0;
        float saveStatusTimer_ = 0.0f;
        std::string saveStatusMessage_{};
        LauncherSection launcherSection_ = LauncherSection::Projects;
        ContentCategory contentCategory_ = ContentCategory::All;
        std::array<char, 128> launcherProjectName_{};
        std::array<char, 512> launcherProjectLocation_{};
        std::array<char, 512> openProjectPath_{};
        std::array<char, 128> createShaderName_{};
        std::array<char, 128> createFolderName_{};
        std::array<char, 128> shaderSearch_{};
        std::filesystem::path recentProjectsFile_{};
        std::vector<std::filesystem::path> recentProjects_{};
        Neo::Core::Project currentProject_{};
        int selectedSceneNode_ = -1;
        int selectionPivotSceneNode_ = -1;
        int selectedContentItem_ = 0;
        std::array<char, 128> contentSearch_{};
        std::string contentFolder_{};
        bool staticMeshEditorOpen_ = false;
        std::string staticMeshEditorAssetPath_{};
        StaticMeshPreviewMode staticMeshPreviewMode_ = StaticMeshPreviewMode::Solid;
        CameraState staticMeshEditorCamera_{ { 0.0f, 1.5f, -6.0f }, 0.0f, 0.0f, 7.5f, 0.12f };
        bool staticMeshPreviewCameraActive_ = false;
        bool staticMeshEditorGizmoActive_ = false;
        POINT staticMeshPreviewCameraAnchorScreen_{};
        std::vector<std::pair<std::string, std::string>> visibleContentFolders_{};
        std::vector<std::pair<std::size_t, Neo::Core::AssetRecord>> visibleContentAssets_{};
        std::unordered_map<std::string, MeshCollisionSettings> meshCollisionSettings_{};
        std::unordered_map<std::string, StaticMeshPreviewData> staticMeshPreviewCache_{};
        std::vector<bool> selectedSceneNodes_{ false, false };
        std::vector<SceneNodeState> sceneNodes_{
            SceneNodeState{ SceneNodeKind::EditorCamera, "Editor Camera", TransformState{ { 0.0f, 2.5f, -8.0f }, { -2.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } } },
            SceneNodeState{ SceneNodeKind::DynamicBox, "Cube", TransformState{ { 0.0f, 3.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } } }
        };
        std::vector<EditorUndoState> undoStack_{};
        std::vector<StaticMeshEditorUndoState> staticMeshEditorUndoStack_{};
        std::uint64_t editorUndoSequence_ = 0;
        bool sceneEditTransactionActive_ = false;
        bool staticMeshEditorEditTransactionActive_ = false;
        bool createShaderPopupQueued_ = false;
        bool createFolderPopupQueued_ = false;
        bool textureCompressionActive_ = false;
        std::size_t textureCompressionCompleted_ = 0;
        std::size_t textureCompressionTotal_ = 0;
        std::string textureCompressionCurrent_{};
        std::string textureCompressionError_{};
        std::vector<std::filesystem::path> textureCompressionQueue_{};
        bool meshConversionActive_ = false;
        std::size_t meshConversionCompleted_ = 0;
        std::size_t meshConversionTotal_ = 0;
        std::string meshConversionCurrent_{};
        std::string meshConversionError_{};
        std::vector<std::filesystem::path> meshConversionQueue_{};
        std::vector<TransformState> playSessionTransformBackup_{};
        CameraState camera_{};
        Neo::Core::JobSystem engineJobSystem_{};
        Neo::Core::AssetDatabase assetDatabase_{ engineJobSystem_ };
        Neo::Core::FramePipeline framePipeline_{};
        Neo::Core::FrameArena frameArena_{ 2 * 1024 * 1024 };
        Dx12Renderer renderer_{};
        PhysicsWorld physics_{};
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
