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
#include <fstream>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <thread>

#include <Windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <dxgi1_6.h>
#include <shobjidl.h>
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

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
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
    constexpr UINT kRtvDescriptorCount = kFrameCount + 1;
    constexpr UINT kImGuiDescriptorCount = 32;
    constexpr UINT kSceneVertexCapacity = 8192;
    constexpr float kSidebarSplitterWidth = 6.0f;
    constexpr float kPhysicsFixedDelta = 1.0f / 60.0f;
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
        std::filesystem::path candidate = directory / fileName;
        if (!std::filesystem::exists(candidate))
        {
            return candidate;
        }

        const std::filesystem::path stem = fileName.stem();
        const std::filesystem::path extension = fileName.extension();
        for (int index = 1; index < 1000; ++index)
        {
            std::filesystem::path suffix = stem;
            suffix += "_" + std::to_string(index);
            suffix += extension;
            candidate = directory / suffix;
            if (!std::filesystem::exists(candidate))
            {
                return candidate;
            }
        }

        return directory / (stem.string() + "_copy" + extension.string());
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
            return asset.type == "Mesh";
        case ContentCategory::Textures:
            return asset.type == "Texture";
        case ContentCategory::Audio:
            return asset.type == "Audio";
        case ContentCategory::Data:
            return asset.type == "Data";
        case ContentCategory::Materials:
            return asset.type == "Material";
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

    void AppendLine(std::vector<SceneVertex>& output, const Vec3f& start, const Vec3f& end, const Mat4f& viewProj, const std::array<float, 4>& color)
    {
        AppendVertex(output, TransformPoint(start, viewProj), Vec3f{}, color);
        AppendVertex(output, TransformPoint(end, viewProj), Vec3f{}, color);
    }

    void AppendLine(std::vector<SceneVertex>& output, const Vec4f& start, const Vec4f& end, const std::array<float, 4>& color)
    {
        AppendVertex(output, start, Vec3f{}, color);
        AppendVertex(output, end, Vec3f{}, color);
    }

    void AppendCube(std::vector<SceneVertex>& output, const Mat4f& model, const Mat4f& viewProj, const std::array<float, 4>& color)
    {
        const Mat4f mvp = Multiply(viewProj, model);
        std::array<Vec4f, kUnitCubeCorners.size()> transformedCorners{};
        for (std::size_t cornerIndex = 0; cornerIndex < kUnitCubeCorners.size(); ++cornerIndex)
        {
            transformedCorners[cornerIndex] = TransformPoint(kUnitCubeCorners[cornerIndex], mvp);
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

    void AppendWireCube(std::vector<SceneVertex>& output, const Mat4f& model, const Mat4f& viewProj, const std::array<float, 4>& color)
    {
        const Mat4f mvp = Multiply(viewProj, model);
        std::array<Vec4f, kUnitCubeCorners.size()> transformedCorners{};
        for (std::size_t cornerIndex = 0; cornerIndex < kUnitCubeCorners.size(); ++cornerIndex)
        {
            transformedCorners[cornerIndex] = TransformPoint(kUnitCubeCorners[cornerIndex], mvp);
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

    struct TransformState
    {
        std::array<float, 3> position{ 0.0f, 0.0f, 0.0f };
        std::array<float, 3> rotation{ 0.0f, 0.0f, 0.0f };
        std::array<float, 3> scale{ 1.0f, 1.0f, 1.0f };
    };

    Mat4f ComposeTransform(const TransformState& transform)
    {
        const Vec3f position{ transform.position[0], transform.position[1], transform.position[2] };
        const Vec3f scale{ transform.scale[0], transform.scale[1], transform.scale[2] };
        const Mat4f scaleMatrix = Scale(scale);
        const Mat4f rotationMatrix = Multiply(Multiply(RotationZ(transform.rotation[2]), RotationY(transform.rotation[1])), RotationX(transform.rotation[0]));
        return Multiply(Translation(position), Multiply(rotationMatrix, scaleMatrix));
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
        while (degrees > 180.0f)
        {
            degrees -= 360.0f;
        }
        while (degrees < -180.0f)
        {
            degrees += 360.0f;
        }
        return degrees;
    }

    Vec3f ExtractPoint3(const Vec4f& value)
    {
        return Vec3f{ value.x, value.y, value.z };
    }

    std::array<float, 4> BrightenColor(const std::array<float, 4>& color, float factor)
    {
        return MakeColor(
            std::clamp(color[0] * factor, 0.0f, 1.0f),
            std::clamp(color[1] * factor, 0.0f, 1.0f),
            std::clamp(color[2] * factor, 0.0f, 1.0f),
            color[3]);
    }

    const std::array<Vec3f, 5> kCameraGlyphLocalPoints
    {
        Vec3f{ 0.0f, 0.0f, 0.0f },
        Vec3f{ -0.65f, 0.45f, 1.1f },
        Vec3f{ 0.65f, 0.45f, 1.1f },
        Vec3f{ 0.65f, -0.45f, 1.1f },
        Vec3f{ -0.65f, -0.45f, 1.1f }
    };

    void AppendCameraGlyph(std::vector<SceneVertex>& output, const TransformState& transform, const Mat4f& viewProj, const std::array<float, 4>& color)
    {
        const Mat4f mvp = Multiply(viewProj, ComposeTransform(transform));
        std::array<Vec4f, 5> transformedPoints{};
        for (std::size_t i = 0; i < kCameraGlyphLocalPoints.size(); ++i)
        {
            transformedPoints[i] = TransformPoint(kCameraGlyphLocalPoints[i], mvp);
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

    enum class SceneNodeKind
    {
        EditorCamera = 0,
        SceneCamera = 1,
        PhysicsFloor = 2,
        DynamicBox = 3,
        StaticBox = 4
    };

    struct SceneNodeState
    {
        SceneNodeKind kind = SceneNodeKind::EditorCamera;
        std::string name{};
        TransformState transform{};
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
        std::vector<SceneNodeState> sceneNodes{};
        std::vector<bool> selectedSceneNodes{};
        int selectedSceneNode = -1;
        int selectionPivotSceneNode = -1;
        CameraState camera{};
        TransformState playSessionDynamicBoxBackup{};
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
            return "Dynamic Body";
        case SceneNodeKind::StaticBox:
            return "Static Box";
        default:
            return "Runtime Object";
        }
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
        static constexpr ObjectLayer NUM_LAYERS = 2;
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
                return true;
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

            BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();

            BoxShapeSettings floorShapeSettings(Vec3(100.0f, 1.0f, 100.0f));
            floorShapeSettings.SetEmbedded();
            ShapeSettings::ShapeResult floorShapeResult = floorShapeSettings.Create();
            if (floorShapeResult.HasError())
            {
                throw std::runtime_error("Failed to create floor shape.");
            }

            ShapeRefC floorShape = floorShapeResult.Get();
            BodyCreationSettings floorSettings(
                floorShape,
                RVec3(0.0, -1.0, 0.0),
                Quat::sIdentity(),
                EMotionType::Static,
                PhysicsLayers::NON_MOVING);

            Body* floorBody = bodyInterface.CreateBody(floorSettings);
            if (floorBody == nullptr)
            {
                throw std::runtime_error("Failed to create floor body.");
            }

            floorBodyId_ = floorBody->GetID();
            bodyInterface.AddBody(floorBodyId_, EActivation::DontActivate);
            hasFloorBody_ = true;

            BodyCreationSettings boxSettings(
                new BoxShape(Vec3(0.5f, 0.5f, 0.5f)),
                RVec3(0.0, 3.0, 0.0),
                Quat::sIdentity(),
                EMotionType::Dynamic,
                PhysicsLayers::MOVING);

            dynamicBoxBodyId_ = bodyInterface.CreateAndAddBody(boxSettings, EActivation::Activate);
            bodyInterface.SetLinearVelocity(dynamicBoxBodyId_, Vec3(0.5f, -2.0f, 0.0f));
            hasDynamicBoxBody_ = true;

            physicsSystem_.OptimizeBroadPhase();
            initialized_ = true;
        }

        void Shutdown()
        {
            const bool needsCleanup = initialized_ || factoryCreated_ || typesRegistered_ || hasFloorBody_ || hasDynamicBoxBody_;
            if (!needsCleanup)
            {
                return;
            }

            if (hasDynamicBoxBody_ || hasFloorBody_)
            {
                BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();

                if (hasDynamicBoxBody_)
                {
                    bodyInterface.RemoveBody(dynamicBoxBodyId_);
                    bodyInterface.DestroyBody(dynamicBoxBodyId_);
                    hasDynamicBoxBody_ = false;
                }

                if (hasFloorBody_)
                {
                    bodyInterface.RemoveBody(floorBodyId_);
                    bodyInterface.DestroyBody(floorBodyId_);
                    hasFloorBody_ = false;
                }
            }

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

        RVec3 GetDynamicBoxPosition() const
        {
            return physicsSystem_.GetBodyInterface().GetCenterOfMassPosition(dynamicBoxBodyId_);
        }

        Vec3 GetDynamicBoxVelocity() const
        {
            return physicsSystem_.GetBodyInterface().GetLinearVelocity(dynamicBoxBodyId_);
        }

        void SetDynamicBoxPosition(const Vec3f& position)
        {
            if (!initialized_ || !hasDynamicBoxBody_)
            {
                return;
            }

            BodyInterface& bodyInterface = physicsSystem_.GetBodyInterface();
            bodyInterface.SetPosition(dynamicBoxBodyId_, RVec3(position.x, position.y, position.z), EActivation::DontActivate);
            bodyInterface.SetLinearVelocity(dynamicBoxBodyId_, Vec3::sZero());
            bodyInterface.SetAngularVelocity(dynamicBoxBodyId_, Vec3::sZero());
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
        BPLayerInterfaceImpl broadPhaseLayerInterface_;
        ObjectVsBroadPhaseLayerFilterImpl objectVsBroadPhaseLayerFilter_;
        ObjectLayerPairFilterImpl objectLayerPairFilter_;
        PhysicsSystem physicsSystem_;
        std::unique_ptr<TempAllocatorImpl> tempAllocator_;
        std::unique_ptr<JobSystemThreadPool> jobSystem_;
        bool initialized_ = false;
        bool factoryCreated_ = false;
        bool typesRegistered_ = false;
        bool hasFloorBody_ = false;
        bool hasDynamicBoxBody_ = false;
        BodyID floorBodyId_;
        BodyID dynamicBoxBodyId_;
        float accumulator_ = 0.0f;
        int substepsThisFrame_ = 0;
    };

    class Dx12Renderer
    {
    public:
        struct ImGuiDescriptorAllocator
        {
            void Initialize(ID3D12DescriptorHeap* heap, UINT descriptorSize)
            {
                heap_ = heap;
                descriptorSize_ = descriptorSize;
                used_.fill(false);
            }

            void Allocate(D3D12_CPU_DESCRIPTOR_HANDLE* outCpu, D3D12_GPU_DESCRIPTOR_HANDLE* outGpu)
            {
                for (UINT index = 0; index < kImGuiDescriptorCount; ++index)
                {
                    if (used_[index])
                    {
                        continue;
                    }

                    used_[index] = true;
                    *outCpu = heap_->GetCPUDescriptorHandleForHeapStart();
                    *outGpu = heap_->GetGPUDescriptorHandleForHeapStart();
                    outCpu->ptr += static_cast<SIZE_T>(index) * static_cast<SIZE_T>(descriptorSize_);
                    outGpu->ptr += static_cast<UINT64>(index) * static_cast<UINT64>(descriptorSize_);
                    return;
                }

                throw std::runtime_error("ImGui SRV descriptor heap is full.");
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
                if (index < kImGuiDescriptorCount)
                {
                    used_[index] = false;
                }
            }

        private:
            ID3D12DescriptorHeap* heap_ = nullptr;
            UINT descriptorSize_ = 0;
            std::array<bool, kImGuiDescriptorCount> used_{};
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

            cachedSceneNodes_.clear();
            cachedSelection_.clear();
            scenePassValid_ = false;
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

        void RenderScene(
            const std::vector<SceneNodeState>& sceneNodes,
            const std::vector<bool>& selectedSceneNodes,
            const CameraState& camera,
            const PhysicsWorld& physics,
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

            EnsureSceneResources(std::max(1u, static_cast<UINT>(viewportSize.x)), std::max(1u, static_cast<UINT>(viewportSize.y)));

            if (sceneWidth_ == 0 || sceneHeight_ == 0 || sceneColorTexture_ == nullptr || sceneDepthTexture_ == nullptr)
            {
                return;
            }

            if (ScenePassMatches(sceneNodes, selectedSceneNodes, camera, viewportMode))
            {
                return;
            }

            const Vec3f cameraPosition{ camera.position[0], camera.position[1], camera.position[2] };
            const Vec3f cameraForward = GetCameraForward(camera.yawDegrees, camera.pitchDegrees);
            const Vec3f cameraTarget = cameraPosition + cameraForward;
            const Mat4f viewMatrix = LookAtLH(cameraPosition, cameraTarget, Vec3f{ 0.0f, 1.0f, 0.0f });
            const Mat4f projectionMatrix = PerspectiveFovLH(65.0f, static_cast<float>(sceneWidth_) / static_cast<float>(sceneHeight_), 0.1f, 500.0f);
            const Mat4f viewProj = Multiply(projectionMatrix, viewMatrix);

            sceneTriangleScratch_.clear();
            sceneLineScratch_.clear();
            sceneOverlayLineScratch_.clear();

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

            auto nodeDisplayTransform = [&](const SceneNodeState& node) -> TransformState
            {
                TransformState transform = node.transform;
                if (node.kind == SceneNodeKind::DynamicBox && viewportMode == ViewportMode::Play)
                {
                    const RVec3 physicsPosition = physics.GetDynamicBoxPosition();
                    transform.position =
                    {
                        static_cast<float>(physicsPosition.GetX()),
                        static_cast<float>(physicsPosition.GetY()),
                        static_cast<float>(physicsPosition.GetZ())
                    };
                }
                return transform;
            };

            constexpr int kGridExtent = 48;
            constexpr int kGridStep = 1;
            constexpr float kGridHeight = 0.015f;
            for (int x = -kGridExtent; x <= kGridExtent; x += kGridStep)
            {
                const std::array<float, 4>& lineColor = (x % 5 == 0) ? gridMajorColor : gridColor;
                AppendLine(sceneLineScratch_, Vec3f{ static_cast<float>(x), kGridHeight, static_cast<float>(-kGridExtent) }, Vec3f{ static_cast<float>(x), kGridHeight, static_cast<float>(kGridExtent) }, viewProj, lineColor);
            }
            for (int z = -kGridExtent; z <= kGridExtent; z += kGridStep)
            {
                const std::array<float, 4>& lineColor = (z % 5 == 0) ? gridMajorColor : gridColor;
                AppendLine(sceneLineScratch_, Vec3f{ static_cast<float>(-kGridExtent), kGridHeight, static_cast<float>(z) }, Vec3f{ static_cast<float>(kGridExtent), kGridHeight, static_cast<float>(z) }, viewProj, lineColor);
            }

            AppendLine(sceneLineScratch_, Vec3f{ -4.0f, kGridHeight, 0.0f }, Vec3f{ 4.0f, kGridHeight, 0.0f }, viewProj, axisXColor);
            AppendLine(sceneLineScratch_, Vec3f{ 0.0f, 0.0f, 0.0f }, Vec3f{ 0.0f, 4.0f, 0.0f }, viewProj, axisYColor);
            AppendLine(sceneLineScratch_, Vec3f{ 0.0f, kGridHeight, -4.0f }, Vec3f{ 0.0f, kGridHeight, 4.0f }, viewProj, axisZColor);

            for (std::size_t i = 0; i < sceneNodes.size(); ++i)
            {
                const SceneNodeState& node = sceneNodes[i];
                const TransformState renderTransform = nodeDisplayTransform(node);
                const Mat4f modelMatrix = ComposeTransform(renderTransform);
                const bool selected = selectedSceneNodes[i];

                switch (node.kind)
                {
                case SceneNodeKind::PhysicsFloor:
                    AppendCube(sceneTriangleScratch_, modelMatrix, viewProj, selected ? floorSelectedColor : floorColor);
                    if (selected)
                    {
                        AppendWireCube(sceneLineScratch_, modelMatrix, viewProj, selectionColor);
                    }
                    break;

                case SceneNodeKind::DynamicBox:
                    AppendCube(sceneTriangleScratch_, modelMatrix, viewProj, selected ? boxSelectedColor : boxColor);
                    if (selected)
                    {
                        AppendWireCube(sceneLineScratch_, modelMatrix, viewProj, BrightenColor(boxSelectedColor, 1.15f));
                    }
                    break;

                case SceneNodeKind::StaticBox:
                    AppendCube(sceneTriangleScratch_, modelMatrix, viewProj, selected ? boxSelectedColor : floorColor);
                    if (selected)
                    {
                        AppendWireCube(sceneLineScratch_, modelMatrix, viewProj, selectionColor);
                    }
                    break;

                case SceneNodeKind::SceneCamera:
                    AppendCameraGlyph(sceneLineScratch_, renderTransform, viewProj, selected ? selectionColor : cameraColor);
                    break;
                }
            }

            const UINT triangleVertexCount = static_cast<UINT>(sceneTriangleScratch_.size());
            const UINT lineVertexCount = static_cast<UINT>(sceneLineScratch_.size());
            const UINT overlayLineVertexCount = static_cast<UINT>(sceneOverlayLineScratch_.size());

            if (triangleVertexCount > sceneTriangleVertexCapacity_)
            {
                ResizeSceneVertexBuffer(sceneTriangleVertexBuffer_, sceneTriangleMapped_, sceneTriangleVertexCapacity_, triangleVertexCount);
            }
            if (lineVertexCount > sceneLineVertexCapacity_)
            {
                ResizeSceneVertexBuffer(sceneLineVertexBuffer_, sceneLineMapped_, sceneLineVertexCapacity_, lineVertexCount);
            }
            if (overlayLineVertexCount > sceneOverlayLineVertexCapacity_)
            {
                ResizeSceneVertexBuffer(sceneOverlayLineVertexBuffer_, sceneOverlayLineMapped_, sceneOverlayLineVertexCapacity_, overlayLineVertexCount);
            }

            if (triangleVertexCount > 0)
            {
                std::memcpy(sceneTriangleMapped_, sceneTriangleScratch_.data(), static_cast<std::size_t>(triangleVertexCount) * sizeof(SceneVertex));
            }
            if (lineVertexCount > 0)
            {
                std::memcpy(sceneLineMapped_, sceneLineScratch_.data(), static_cast<std::size_t>(lineVertexCount) * sizeof(SceneVertex));
            }
            if (overlayLineVertexCount > 0)
            {
                std::memcpy(sceneOverlayLineMapped_, sceneOverlayLineScratch_.data(), static_cast<std::size_t>(overlayLineVertexCount) * sizeof(SceneVertex));
            }

            sceneTriangleVbv_.BufferLocation = sceneTriangleVertexBuffer_->GetGPUVirtualAddress();
            sceneTriangleVbv_.StrideInBytes = sizeof(SceneVertex);
            sceneTriangleVbv_.SizeInBytes = triangleVertexCount * static_cast<UINT>(sizeof(SceneVertex));

            sceneLineVbv_.BufferLocation = sceneLineVertexBuffer_->GetGPUVirtualAddress();
            sceneLineVbv_.StrideInBytes = sizeof(SceneVertex);
            sceneLineVbv_.SizeInBytes = lineVertexCount * static_cast<UINT>(sizeof(SceneVertex));

            sceneOverlayLineVbv_.BufferLocation = sceneOverlayLineVertexBuffer_->GetGPUVirtualAddress();
            sceneOverlayLineVbv_.StrideInBytes = sizeof(SceneVertex);
            sceneOverlayLineVbv_.SizeInBytes = overlayLineVertexCount * static_cast<UINT>(sizeof(SceneVertex));

            const D3D12_RESOURCE_BARRIER toRenderTarget = TransitionBarrier(
                sceneColorTexture_.Get(),
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                D3D12_RESOURCE_STATE_RENDER_TARGET);
            commandList_->ResourceBarrier(1, &toRenderTarget);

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

            const D3D12_CPU_DESCRIPTOR_HANDLE sceneRtv = sceneRtvHandle_;
            const D3D12_CPU_DESCRIPTOR_HANDLE sceneDsv = sceneDsvHandle_;
            commandList_->OMSetRenderTargets(1, &sceneRtv, FALSE, &sceneDsv);
            commandList_->ClearRenderTargetView(sceneRtv, clearColor_.data(), 0, nullptr);
            commandList_->ClearDepthStencilView(sceneDsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

            commandList_->SetGraphicsRootSignature(sceneRootSignature_.Get());
            commandList_->SetPipelineState(sceneSkyPso_.Get());
            commandList_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            commandList_->DrawInstanced(3, 1, 0, 0);

            if (triangleVertexCount > 0)
            {
                commandList_->SetPipelineState(sceneTrianglePso_.Get());
                commandList_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                commandList_->IASetVertexBuffers(0, 1, &sceneTriangleVbv_);
                commandList_->DrawInstanced(triangleVertexCount, 1, 0, 0);
            }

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

            const D3D12_RESOURCE_BARRIER toShaderResource = TransitionBarrier(
                sceneColorTexture_.Get(),
                D3D12_RESOURCE_STATE_RENDER_TARGET,
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            commandList_->ResourceBarrier(1, &toShaderResource);
            UpdateScenePassCache(sceneNodes, selectedSceneNodes, camera, viewportMode);
        }

    private:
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
            descriptorAllocator_.Initialize(srvHeap_.Get(), device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV));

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
            static constexpr const char* kSolidVertexShaderSource = R"(
struct VSInput
{
    float4 position : POSITION;
    float4 normal : NORMAL;
    float4 color : COLOR;
};

struct VSOutput
{
    float4 position : SV_Position;
    float3 normal : NORMAL;
    float4 color : COLOR;
};

VSOutput main(VSInput input)
{
    VSOutput output;
    output.position = input.position;
    output.normal = input.normal.xyz;
    output.color = input.color;
    return output;
}
)";

            static constexpr const char* kSolidPixelShaderSource = R"(
struct PSInput
{
    float4 position : SV_Position;
    float3 normal : NORMAL;
    float4 color : COLOR;
};

float4 main(PSInput input) : SV_Target
{
    float3 normal = normalize(input.normal);
    float3 lightDir = normalize(float3(-0.45, 0.84, -0.30));
    float direct = saturate(dot(normal, lightDir));
    float hemi = saturate(normal.y * 0.5 + 0.5);
    float lighting = 0.18 + direct * 0.56 + hemi * 0.26;
    return float4(input.color.rgb * lighting, input.color.a);
}
)";

            static constexpr const char* kLineVertexShaderSource = R"(
struct VSInput
{
    float4 position : POSITION;
    float4 normal : NORMAL;
    float4 color : COLOR;
};

struct VSOutput
{
    float4 position : SV_Position;
    float4 color : COLOR;
};

VSOutput main(VSInput input)
{
    VSOutput output;
    output.position = input.position;
    output.color = input.color;
    return output;
}
)";

            static constexpr const char* kLinePixelShaderSource = R"(
struct PSInput
{
    float4 position : SV_Position;
    float4 color : COLOR;
};

float4 main(PSInput input) : SV_Target
{
    return input.color;
}
)";

            static constexpr const char* kSkyVertexShaderSource = R"(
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

            static constexpr const char* kSkyPixelShaderSource = R"(
struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target
{
    float horizon = saturate(input.uv.y);
    float3 zenith = float3(0.06, 0.10, 0.18);
    float3 upper = float3(0.12, 0.21, 0.35);
    float3 horizonGlow = float3(0.28, 0.34, 0.39);
    float3 sky = lerp(zenith, upper, saturate(horizon * 0.85));
    sky = lerp(horizonGlow, sky, smoothstep(0.08, 0.52, horizon));
    return float4(sky, 1.0);
}
)";

            auto compileShader = [](const char* source, const char* entryPoint, const char* target) -> ComPtr<ID3DBlob>
            {
                ComPtr<ID3DBlob> blob;
                ComPtr<ID3DBlob> errorBlob;
                const UINT compileFlags = D3DCOMPILE_ENABLE_STRICTNESS;
                HRESULT hr = D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr, entryPoint, target, compileFlags, 0, &blob, &errorBlob);
                if (FAILED(hr))
                {
                    std::string message = "Failed to compile scene shader.";
                    if (errorBlob != nullptr && errorBlob->GetBufferPointer() != nullptr)
                    {
                        message += " ";
                        message += static_cast<const char*>(errorBlob->GetBufferPointer());
                    }
                    throw std::runtime_error(message);
                }
                return blob;
            };

            const ComPtr<ID3DBlob> solidVertexShader = compileShader(kSolidVertexShaderSource, "main", "vs_5_0");
            const ComPtr<ID3DBlob> solidPixelShader = compileShader(kSolidPixelShaderSource, "main", "ps_5_0");
            const ComPtr<ID3DBlob> lineVertexShader = compileShader(kLineVertexShaderSource, "main", "vs_5_0");
            const ComPtr<ID3DBlob> linePixelShader = compileShader(kLinePixelShaderSource, "main", "ps_5_0");
            const ComPtr<ID3DBlob> skyVertexShader = compileShader(kSkyVertexShaderSource, "main", "vs_5_0");
            const ComPtr<ID3DBlob> skyPixelShader = compileShader(kSkyPixelShaderSource, "main", "ps_5_0");

            D3D12_ROOT_SIGNATURE_DESC rootSignatureDesc{};
            rootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

            ComPtr<ID3DBlob> rootSignatureBlob;
            ComPtr<ID3DBlob> rootSignatureErrorBlob;
            ThrowIfFailed(
                D3D12SerializeRootSignature(&rootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rootSignatureBlob, &rootSignatureErrorBlob),
                "Failed to serialize scene root signature.");
            ThrowIfFailed(
                device_->CreateRootSignature(0, rootSignatureBlob->GetBufferPointer(), rootSignatureBlob->GetBufferSize(), IID_PPV_ARGS(&sceneRootSignature_)),
                "Failed to create scene root signature.");

            const D3D12_INPUT_ELEMENT_DESC inputLayout[] =
            {
                { "POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                { "NORMAL", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, sizeof(float) * 4, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, sizeof(float) * 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            };

            auto createPso = [&](const ComPtr<ID3DBlob>& vertexShader,
                                 const ComPtr<ID3DBlob>& pixelShader,
                                 D3D12_PRIMITIVE_TOPOLOGY_TYPE topology,
                                 bool enableDepth,
                                 bool useInputLayout,
                                 ComPtr<ID3D12PipelineState>& outPso)
            {
                D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
                psoDesc.pRootSignature = sceneRootSignature_.Get();
                psoDesc.VS = { vertexShader->GetBufferPointer(), vertexShader->GetBufferSize() };
                psoDesc.PS = { pixelShader->GetBufferPointer(), pixelShader->GetBufferSize() };
                psoDesc.BlendState = {};
                psoDesc.SampleMask = UINT_MAX;
                psoDesc.RasterizerState = {};
                psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
                psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
                psoDesc.RasterizerState.FrontCounterClockwise = FALSE;
                psoDesc.RasterizerState.DepthClipEnable = TRUE;
                psoDesc.DepthStencilState = {};
                psoDesc.DepthStencilState.DepthEnable = enableDepth ? TRUE : FALSE;
                psoDesc.DepthStencilState.DepthWriteMask = enableDepth ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
                psoDesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
                if (useInputLayout)
                {
                    psoDesc.InputLayout = { inputLayout, static_cast<UINT>(sizeof(inputLayout) / sizeof(inputLayout[0])) };
                }
                psoDesc.PrimitiveTopologyType = topology;
                psoDesc.NumRenderTargets = 1;
                psoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
                psoDesc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
                psoDesc.SampleDesc.Count = 1;

                D3D12_RENDER_TARGET_BLEND_DESC& rtBlend = psoDesc.BlendState.RenderTarget[0];
                rtBlend.BlendEnable = FALSE;
                rtBlend.LogicOpEnable = FALSE;
                rtBlend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

                ThrowIfFailed(device_->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&outPso)), "Failed to create scene pipeline state.");
            };

            createPso(skyVertexShader, skyPixelShader, D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, false, false, sceneSkyPso_);
            createPso(solidVertexShader, solidPixelShader, D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, true, true, sceneTrianglePso_);
            createPso(lineVertexShader, linePixelShader, D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE, true, true, sceneLinePso_);
            createPso(lineVertexShader, linePixelShader, D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE, false, true, sceneOverlayLinePso_);

            ResizeSceneVertexBuffer(sceneTriangleVertexBuffer_, sceneTriangleMapped_, sceneTriangleVertexCapacity_, kSceneVertexCapacity);
            ResizeSceneVertexBuffer(sceneLineVertexBuffer_, sceneLineMapped_, sceneLineVertexCapacity_, kSceneVertexCapacity);
            ResizeSceneVertexBuffer(sceneOverlayLineVertexBuffer_, sceneOverlayLineMapped_, sceneOverlayLineVertexCapacity_, kSceneVertexCapacity);
            sceneTriangleScratch_.reserve(2048);
            sceneLineScratch_.reserve(4096);
            sceneOverlayLineScratch_.reserve(1536);
        }

        void EnsureSceneResources(UINT width, UINT height)
        {
            width = std::max<UINT>(width, 1u);
            height = std::max<UINT>(height, 1u);

            if (sceneColorTexture_ != nullptr && sceneWidth_ == width && sceneHeight_ == height)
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

            D3D12_CPU_DESCRIPTOR_HANDLE sceneRtvHandle = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
            sceneRtvHandle.ptr += static_cast<SIZE_T>(kFrameCount) * static_cast<SIZE_T>(rtvDescriptorSize_);
            sceneRtvHandle_ = sceneRtvHandle;
            device_->CreateRenderTargetView(sceneColorTexture_.Get(), nullptr, sceneRtvHandle_);

            D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
            dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
            dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;

            D3D12_RESOURCE_DESC depthDesc{};
            depthDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            depthDesc.Width = sceneWidth_;
            depthDesc.Height = sceneHeight_;
            depthDesc.DepthOrArraySize = 1;
            depthDesc.MipLevels = 1;
            depthDesc.Format = DXGI_FORMAT_D32_FLOAT;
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
                    D3D12_RESOURCE_STATE_DEPTH_WRITE,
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
            scenePassValid_ = false;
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

        bool ScenePassMatches(
            const std::vector<SceneNodeState>& sceneNodes,
            const std::vector<bool>& selectedSceneNodes,
            const CameraState& camera,
            ViewportMode viewportMode) const
        {
            if (!scenePassValid_ || cachedViewportMode_ != viewportMode)
            {
                return false;
            }

            if (cachedCameraPosition_ != camera.position
                || cachedCameraYawDegrees_ != camera.yawDegrees
                || cachedCameraPitchDegrees_ != camera.pitchDegrees)
            {
                return false;
            }

            if (cachedSelection_ != selectedSceneNodes || cachedSceneNodes_.size() != sceneNodes.size())
            {
                return false;
            }

            for (std::size_t index = 0; index < sceneNodes.size(); ++index)
            {
                const CachedSceneNodeState& cachedNode = cachedSceneNodes_[index];
                const SceneNodeState& currentNode = sceneNodes[index];
                if (cachedNode.kind != currentNode.kind
                    || cachedNode.transform.position != currentNode.transform.position
                    || cachedNode.transform.rotation != currentNode.transform.rotation
                    || cachedNode.transform.scale != currentNode.transform.scale)
                {
                    return false;
                }
            }

            return true;
        }

        void UpdateScenePassCache(
            const std::vector<SceneNodeState>& sceneNodes,
            const std::vector<bool>& selectedSceneNodes,
            const CameraState& camera,
            ViewportMode viewportMode)
        {
            cachedSceneNodes_.resize(sceneNodes.size());
            for (std::size_t index = 0; index < sceneNodes.size(); ++index)
            {
                cachedSceneNodes_[index].kind = sceneNodes[index].kind;
                cachedSceneNodes_[index].transform = sceneNodes[index].transform;
            }

            cachedSelection_ = selectedSceneNodes;
            cachedCameraPosition_ = camera.position;
            cachedCameraYawDegrees_ = camera.yawDegrees;
            cachedCameraPitchDegrees_ = camera.pitchDegrees;
            cachedViewportMode_ = viewportMode;
            scenePassValid_ = true;
        }

        static void AllocateImGuiDescriptor(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* outCpuHandle, D3D12_GPU_DESCRIPTOR_HANDLE* outGpuHandle)
        {
            auto* allocator = static_cast<ImGuiDescriptorAllocator*>(info->UserData);
            allocator->Allocate(outCpuHandle, outGpuHandle);
        }

        static void FreeImGuiDescriptor(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle, D3D12_GPU_DESCRIPTOR_HANDLE)
        {
            auto* allocator = static_cast<ImGuiDescriptorAllocator*>(info->UserData);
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

        struct CachedSceneNodeState
        {
            SceneNodeKind kind = SceneNodeKind::EditorCamera;
            TransformState transform{};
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
        ImGuiDescriptorAllocator descriptorAllocator_{};
        bool imguiContextCreated_ = false;
        bool imguiWin32Initialized_ = false;
        bool imguiDx12Initialized_ = false;
        bool allowTearing_ = false;
        ComPtr<ID3D12RootSignature> sceneRootSignature_;
        ComPtr<ID3D12PipelineState> sceneTrianglePso_;
        ComPtr<ID3D12PipelineState> sceneLinePso_;
        ComPtr<ID3D12PipelineState> sceneOverlayLinePso_;
        ComPtr<ID3D12PipelineState> sceneSkyPso_;
        ComPtr<ID3D12DescriptorHeap> sceneDsvHeap_;
        ComPtr<ID3D12Resource> sceneColorTexture_;
        ComPtr<ID3D12Resource> sceneDepthTexture_;
        ComPtr<ID3D12Resource> sceneTriangleVertexBuffer_;
        ComPtr<ID3D12Resource> sceneLineVertexBuffer_;
        ComPtr<ID3D12Resource> sceneOverlayLineVertexBuffer_;
        SceneVertex* sceneTriangleMapped_ = nullptr;
        SceneVertex* sceneLineMapped_ = nullptr;
        SceneVertex* sceneOverlayLineMapped_ = nullptr;
        UINT sceneTriangleVertexCapacity_ = 0;
        UINT sceneLineVertexCapacity_ = 0;
        UINT sceneOverlayLineVertexCapacity_ = 0;
        D3D12_VERTEX_BUFFER_VIEW sceneTriangleVbv_{};
        D3D12_VERTEX_BUFFER_VIEW sceneLineVbv_{};
        D3D12_VERTEX_BUFFER_VIEW sceneOverlayLineVbv_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneRtvHandle_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneDsvHandle_{};
        D3D12_CPU_DESCRIPTOR_HANDLE sceneSrvCpu_{};
        D3D12_GPU_DESCRIPTOR_HANDLE sceneSrvGpu_{};
        bool sceneSrvAllocated_ = false;
        ImTextureID sceneTextureId_ = 0;
        UINT sceneWidth_ = 0;
        UINT sceneHeight_ = 0;
        std::vector<SceneVertex> sceneTriangleScratch_{};
        std::vector<SceneVertex> sceneLineScratch_{};
        std::vector<SceneVertex> sceneOverlayLineScratch_{};
        std::vector<CachedSceneNodeState> cachedSceneNodes_{};
        std::vector<bool> cachedSelection_{};
        std::array<float, 3> cachedCameraPosition_{ 0.0f, 0.0f, 0.0f };
        float cachedCameraYawDegrees_ = 0.0f;
        float cachedCameraPitchDegrees_ = 0.0f;
        ViewportMode cachedViewportMode_ = ViewportMode::Edit;
        bool scenePassValid_ = false;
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
                SceneNodeState{ SceneNodeKind::PhysicsFloor, "Physics Floor", TransformState{ { 0.0f, -1.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 200.0f, 2.0f, 200.0f } } },
                SceneNodeState{ SceneNodeKind::DynamicBox, "Dynamic Box", TransformState{ { 0.0f, 3.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } } }
            };
            selectedSceneNodes_.assign(sceneNodes_.size(), false);
            selectedSceneNode_ = -1;
            selectionPivotSceneNode_ = -1;
            playSessionDynamicBoxBackup_ = sceneNodes_[2].transform;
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
            selectedContentItem_ = 0;
            contentCategory_ = ContentCategory::All;
            SyncCameraNodeFromCameraState();
            ApplyDynamicBoxNodeToRuntime();
            if (viewportMode_ == ViewportMode::Play)
            {
                SyncDynamicBoxNodeFromPhysics();
            }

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

            constexpr std::array<float, 4> kStageDurations{ 0.18f, 0.22f, 0.20f, 0.18f };
            constexpr std::array<const char*, 4> kStageLabels
            {
                "Loading content database",
                "Refreshing asset index",
                "Loading editor state",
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
                        const int sceneCount = std::max(3, std::stoi(value));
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
                            if (index >= 3)
                            {
                                node.kind = static_cast<SceneNodeKind>(std::clamp(std::stoi(value), 0, 4));
                            }
                        }
                        else if (field == "name")
                        {
                            if (index >= 3)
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
                    }
                }
            }
            catch (...)
            {
            }

            EnsureSelectionStorageMatchesSceneNodes();
            sceneNodes_[0].kind = SceneNodeKind::EditorCamera;
            sceneNodes_[0].name = "Editor Camera";
            sceneNodes_[1].kind = SceneNodeKind::PhysicsFloor;
            sceneNodes_[1].name = "Physics Floor";
            sceneNodes_[2].kind = SceneNodeKind::DynamicBox;
            sceneNodes_[2].name = "Dynamic Box";
        }

        static constexpr int kEditorCameraNodeIndex = 0;
        static constexpr int kPhysicsFloorNodeIndex = 1;
        static constexpr int kDynamicBoxNodeIndex = 2;
        static constexpr int kBuiltinSceneNodeCount = 3;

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
            case SceneNodeKind::StaticBox:
                baseName = "Static Box";
                break;
            default:
                break;
            }

            int suffix = 1;
            for (const SceneNodeState& node : sceneNodes_)
            {
                if (node.kind == kind)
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

            return transform;
        }

        void PushUndoSnapshot()
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                return;
            }

            undoStack_.push_back(EditorUndoState{
                sceneNodes_,
                selectedSceneNodes_,
                selectedSceneNode_,
                selectionPivotSceneNode_,
                camera_,
                playSessionDynamicBoxBackup_ });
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
            playSessionDynamicBoxBackup_ = snapshot.playSessionDynamicBoxBackup;
            EnsureSelectionStorageMatchesSceneNodes();
            ApplyDynamicBoxNodeToRuntime();
            SyncCameraNodeFromCameraState();
            sceneEditTransactionActive_ = false;
            MarkProjectDirty();
            return true;
        }

        void AddSceneNode(SceneNodeKind kind)
        {
            if (viewportMode_ == ViewportMode::Play)
            {
                return;
            }

            PushUndoSnapshot();
            sceneNodes_.push_back(SceneNodeState{ kind, NextSceneNodeName(kind), DefaultAddedNodeTransform(kind) });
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

        void SyncDynamicBoxNodeFromPhysics()
        {
            if (!physics_.IsInitialized())
            {
                return;
            }

            SceneNodeState& node = sceneNodes_[kDynamicBoxNodeIndex];
            const RVec3 physicsPosition = physics_.GetDynamicBoxPosition();
            node.transform.position =
            {
                static_cast<float>(physicsPosition.GetX()),
                static_cast<float>(physicsPosition.GetY()),
                static_cast<float>(physicsPosition.GetZ())
            };
            node.transform.rotation = { 0.0f, 0.0f, 0.0f };
            node.transform.scale = { 1.0f, 1.0f, 1.0f };
        }

        void ApplyDynamicBoxNodeToRuntime()
        {
            const SceneNodeState& node = sceneNodes_[kDynamicBoxNodeIndex];
            const Vec3f position
            {
                node.transform.position[0],
                node.transform.position[1],
                node.transform.position[2]
            };
            physics_.SetDynamicBoxPosition(position);
        }

        void SyncRuntimeSceneNodes()
        {
            SyncCameraNodeFromCameraState();
            if (viewportMode_ == ViewportMode::Play)
            {
                SyncDynamicBoxNodeFromPhysics();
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
                || node.kind == SceneNodeKind::StaticBox;
        }

        bool SupportsRotationEditing(const SceneNodeState& node) const
        {
            return viewportMode_ == ViewportMode::Edit
                && (node.kind == SceneNodeKind::EditorCamera
                    || node.kind == SceneNodeKind::SceneCamera
                    || node.kind == SceneNodeKind::DynamicBox
                    || node.kind == SceneNodeKind::StaticBox);
        }

        bool SupportsScaleEditing(const SceneNodeState& node) const
        {
            return viewportMode_ == ViewportMode::Edit && (node.kind == SceneNodeKind::DynamicBox || node.kind == SceneNodeKind::StaticBox);
        }

        Vec3f SceneNodeWorldPosition(const SceneNodeState& node) const
        {
            if (node.kind == SceneNodeKind::DynamicBox && viewportMode_ == ViewportMode::Play)
            {
                const RVec3 physicsPosition = physics_.GetDynamicBoxPosition();
                return Vec3f
                {
                    static_cast<float>(physicsPosition.GetX()),
                    static_cast<float>(physicsPosition.GetY()),
                    static_cast<float>(physicsPosition.GetZ())
                };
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
            case SceneNodeKind::SceneCamera:
                for (const Vec3f& point : kCameraGlyphLocalPoints)
                {
                    projectPoint(point);
                }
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
                padding = 16.0f;
                break;
            case SceneNodeKind::PhysicsFloor:
                padding = 10.0f;
                break;
            }

            outMin = ImVec2(minX - padding, minY - padding);
            outMax = ImVec2(maxX + padding, maxY + padding);
            return true;
        }

        TransformState SceneNodeDisplayTransform(const SceneNodeState& node) const
        {
            TransformState transform = node.transform;
            if (node.kind == SceneNodeKind::DynamicBox && viewportMode_ == ViewportMode::Play)
            {
                const Vec3f position = SceneNodeWorldPosition(node);
                transform.position = { position.x, position.y, position.z };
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
                break;
            case SceneNodeKind::DynamicBox:
                ApplyDynamicBoxNodeToRuntime();
                break;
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

            if (mode == ViewportMode::Play)
            {
                ApplyDynamicBoxNodeToRuntime();
            }
            else
            {
                SyncDynamicBoxNodeFromPhysics();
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
                playSessionDynamicBoxBackup_ = sceneNodes_[kDynamicBoxNodeIndex].transform;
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
            sceneNodes_[kDynamicBoxNodeIndex].transform = playSessionDynamicBoxBackup_;
            ApplyDynamicBoxNodeToRuntime();
            SyncDynamicBoxNodeFromPhysics();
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

        int PickSceneNodeFromViewportClick(const ImVec2& canvasPos, const ImVec2& canvasSize, const ImVec2& clickPosition) const
        {
            const Vec3f cameraPosition{ camera_.position[0], camera_.position[1], camera_.position[2] };
            const Vec3f cameraForward = GetCameraForward(camera_.yawDegrees, camera_.pitchDegrees);
            const Mat4f viewMatrix = LookAtLH(cameraPosition, cameraPosition + cameraForward, Vec3f{ 0.0f, 1.0f, 0.0f });
            const Mat4f projectionMatrix = PerspectiveFovLH(65.0f, std::max(0.001f, canvasSize.x) / std::max(0.001f, canvasSize.y), 0.1f, 500.0f);
            const Mat4f viewProj = Multiply(projectionMatrix, viewMatrix);

            int bestIndex = -1;
            float bestDistance = FLT_MAX;

            for (std::size_t i = 0; i < sceneNodes_.size(); ++i)
            {
                if (!IsUserFacingSceneNodeIndex(static_cast<int>(i)))
                {
                    continue;
                }

                const SceneNodeState& node = sceneNodes_[i];
                const TransformState transform = SceneNodeDisplayTransform(node);
                ImVec2 boundsMin{};
                ImVec2 boundsMax{};
                if (ComputeSceneNodeScreenBounds(node, transform, viewProj, canvasPos, canvasSize, boundsMin, boundsMax))
                {
                    float dx = 0.0f;
                    float dy = 0.0f;
                    if (clickPosition.x < boundsMin.x)
                    {
                        dx = boundsMin.x - clickPosition.x;
                    }
                    else if (clickPosition.x > boundsMax.x)
                    {
                        dx = clickPosition.x - boundsMax.x;
                    }
                    if (clickPosition.y < boundsMin.y)
                    {
                        dy = boundsMin.y - clickPosition.y;
                    }
                    else if (clickPosition.y > boundsMax.y)
                    {
                        dy = clickPosition.y - boundsMax.y;
                    }

                    const float rectDistance = std::sqrt(dx * dx + dy * dy);
                    if (rectDistance < bestDistance)
                    {
                        bestDistance = rectDistance;
                        bestIndex = static_cast<int>(i);
                    }
                    if (rectDistance <= 0.0f)
                    {
                        continue;
                    }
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

                const float dx = clickPosition.x - screenCenter.x;
                const float dy = clickPosition.y - screenCenter.y;
                const float distance = std::sqrt(dx * dx + dy * dy);
                if (distance <= threshold && distance < bestDistance)
                {
                    bestDistance = distance;
                    bestIndex = static_cast<int>(i);
                }
            }

            return bestIndex;
        }

        void HandleViewportSelection(const ImVec2& canvasPos, const ImVec2& canvasSize, bool viewportHovered)
        {
            if (!viewportHovered || viewportCameraActive_ || ImGuizmo::IsUsing())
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

            const Vec3f cameraPosition{ camera_.position[0], camera_.position[1], camera_.position[2] };
            const Vec3f cameraForward = GetCameraForward(camera_.yawDegrees, camera_.pitchDegrees);
            const Mat4f viewMatrix = LookAtLH(cameraPosition, cameraPosition + cameraForward, Vec3f{ 0.0f, 1.0f, 0.0f });
            const Mat4f projectionMatrix = PerspectiveFovLH(65.0f, std::max(0.001f, canvasSize.x) / std::max(0.001f, canvasSize.y), 0.1f, 500.0f);
            const TransformState displayTransform = SceneNodeDisplayTransform(*node);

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

            ImGuizmo::OPERATION operation = CurrentImGuizmoOperation();
            if (node->kind == SceneNodeKind::PhysicsFloor)
            {
                return false;
            }
            if (operation == ImGuizmo::TRANSLATE && !SupportsPositionEditing(*node))
            {
                return false;
            }
            if (operation == ImGuizmo::ROTATE && !SupportsRotationEditing(*node))
            {
                return false;
            }
            if (operation == ImGuizmo::SCALE && !SupportsScaleEditing(*node))
            {
                return false;
            }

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

            return ImGuizmo::IsUsing();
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
            std::filesystem::create_directories(currentProject_.ContentPath(), ec);
            if (ec)
            {
                MessageBoxA(hwnd_, "Failed to create the Content folder.", "Import Files", MB_OK | MB_ICONERROR);
                return false;
            }

            std::size_t importedCount = 0;
            for (const std::filesystem::path& sourcePath : sourceFiles)
            {
                if (!std::filesystem::is_regular_file(sourcePath))
                {
                    continue;
                }

                const std::filesystem::path destination = MakeUniquePath(currentProject_.ContentPath(), sourcePath.filename());
                std::filesystem::copy_file(sourcePath, destination, std::filesystem::copy_options::overwrite_existing, ec);
                if (!ec)
                {
                    ++importedCount;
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
            if (mode_ == AppMode::Launcher)
            {
                return;
            }
            DrawInspectorWindow();
            DrawOutlinerWindow();

            DrawContentDrawer(ImVec2(rootPos.x, rootPos.y + contentHeight), ImVec2(rootSize.x, drawerHeight));
            EndSceneEditTransactionIfIdle();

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
                UndoLastEditorChange();
            }

            if (!io.WantTextInput && !io.WantCaptureKeyboard && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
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
            ImGui::TextDisabled("Please wait while the editor prepares the project.");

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
            ImGui::DockBuilderDockWindow("Outliner", dockOutlinerId);
            ImGui::DockBuilderDockWindow("Inspector", dockInspectorId);
            ImGui::DockBuilderFinish(dockspaceId);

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
                    ImGui::TextDisabled("Runtime Physics Floor");
                    ImGui::Separator();
                    ImGui::TextWrapped("This is the static floor collider created by the physics world during startup.");
                    ImGui::Spacing();
                    ImGui::Text("Center: %.2f, %.2f, %.2f",
                        node.transform.position[0],
                        node.transform.position[1],
                        node.transform.position[2]);
                    ImGui::Text("Scale: %.2f, %.2f, %.2f",
                        node.transform.scale[0],
                        node.transform.scale[1],
                        node.transform.scale[2]);
                    ImGui::TextDisabled("Editing is disabled until the engine supports rebuilding static bodies from the editor.");
                    break;
                }
                case SceneNodeKind::DynamicBox:
                case SceneNodeKind::StaticBox:
                {
                    ImGui::TextDisabled(node.kind == SceneNodeKind::DynamicBox ? "Dynamic Physics Body" : "Static Box");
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
                    if (ImGui::Button(node.kind == SceneNodeKind::DynamicBox ? "Reset Box To Spawn" : "Reset Static Box"))
                    {
                        PushUndoSnapshot();
                        node.transform.position = { 0.0f, 3.0f, 0.0f };
                        node.transform.rotation = { 0.0f, 0.0f, 0.0f };
                        node.transform.scale = { 1.0f, 1.0f, 1.0f };
                        ApplySceneNodeEdits(node);
                        MarkProjectDirty();
                    }
                    ImGui::EndDisabled();

                    if (node.kind == SceneNodeKind::DynamicBox)
                    {
                        const RVec3 boxPosition = physics_.GetDynamicBoxPosition();
                        const Vec3 boxVelocity = physics_.GetDynamicBoxVelocity();
                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::TextDisabled("Physics Snapshot");
                        ImGui::Text("Runtime Position: %.2f, %.2f, %.2f",
                            static_cast<double>(boxPosition.GetX()),
                            static_cast<double>(boxPosition.GetY()),
                            static_cast<double>(boxPosition.GetZ()));
                        ImGui::Text("Velocity: %.2f, %.2f, %.2f",
                            static_cast<double>(boxVelocity.GetX()),
                            static_cast<double>(boxVelocity.GetY()),
                            static_cast<double>(boxVelocity.GetZ()));
                    }
                    break;
                }
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::TextDisabled("Notes");
                ImGui::PushTextWrapPos();
                ImGui::TextWrapped("The outliner only shows runtime-backed objects now: camera, static floor, and the dynamic box.");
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

            projectDirty_ = true;
            saveStatusMessage_ = "Unsaved changes";
            saveStatusTimer_ = 1.5f;
            UpdateWindowTitle();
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
            ImGui::Begin("Viewport");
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
            UpdateViewportGizmoHotkeys(viewportHovered);

            const bool selectionModifierDown = IsCtrlModifierDown() || IsShiftModifierDown();
            const bool gizmoUsing = selectionModifierDown ? false : DrawViewportImGuizmo(canvasPos, canvasSize);
            HandleViewportSelection(canvasPos, canvasSize, viewportHovered);
            UpdateViewportCamera(deltaSeconds, viewportHovered && !gizmoUsing && !ImGuizmo::IsOver());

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
                if (ImGui::Selectable("Static Box"))
                {
                    AddSceneNode(SceneNodeKind::StaticBox);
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
                    else if (node->kind == SceneNodeKind::DynamicBox)
                    {
                        const RVec3 boxPosition = physics_.GetDynamicBoxPosition();
                        const Vec3 boxVelocity = physics_.GetDynamicBoxVelocity();
                        ImGui::Text("Physics body active");
                        ImGui::Text("Position: %.2f, %.2f, %.2f", static_cast<double>(boxPosition.GetX()), static_cast<double>(boxPosition.GetY()), static_cast<double>(boxPosition.GetZ()));
                        ImGui::Text("Velocity: %.2f, %.2f, %.2f", static_cast<double>(boxVelocity.GetX()), static_cast<double>(boxVelocity.GetY()), static_cast<double>(boxVelocity.GetZ()));
                    }
                    else if (node->kind == SceneNodeKind::StaticBox)
                    {
                        ImGui::Text("Editor static box.");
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
                    ImGui::TextDisabled("Assets: %zu", entryCount);
                    ImGui::SameLine();
                    ImGui::TextDisabled("|");
                    ImGui::SameLine();
                    ImGui::TextDisabled("Pending: %llu", static_cast<unsigned long long>(assetDatabase_.PendingLoads()));
                    ImGui::SameLine();
                    ImGui::TextDisabled("|");
                    ImGui::SameLine();
                    ImGui::TextDisabled("Right-click empty space for import.");

                    ImGui::Spacing();

                    visibleContentAssets_.clear();
                    visibleContentAssets_.reserve(entryCount);
                    const std::string queryTextLower = ToLowerAsciiCopy(contentSearch_.data());
                    assetDatabase_.VisitEntries([&](const Neo::Core::AssetRecord& asset, std::size_t index)
                    {
                        if (!MatchesContentCategory(asset, contentCategory_))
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
                    ImGui::TextDisabled("(%zu visible)", visibleContentAssets_.size());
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
                        if (ImGui::MenuItem("Refresh"))
                        {
                            assetDatabase_.Refresh();
                        }
                        ImGui::EndPopup();
                    }

                    if (visibleContentAssets_.empty())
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

                        for (std::size_t i = 0; i < visibleContentAssets_.size(); ++i)
                        {
                            const std::size_t index = visibleContentAssets_[i].first;
                            const Neo::Core::AssetRecord& asset = visibleContentAssets_[i].second;

                            if (i % static_cast<std::size_t>(columns) != 0)
                            {
                                ImGui::SameLine(0.0f, cardSpacing);
                            }

                            ImGui::PushID(static_cast<int>(index));
                            ImGui::InvisibleButton("##AssetCard", ImVec2(cardWidth, cardHeight));
                            const bool hovered = ImGui::IsItemHovered();
                            const bool clicked = ImGui::IsItemClicked();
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
        bool dockLayoutInitialized_ = false;
        float saveStatusTimer_ = 0.0f;
        std::string saveStatusMessage_{};
        LauncherSection launcherSection_ = LauncherSection::Projects;
        ContentCategory contentCategory_ = ContentCategory::All;
        std::array<char, 128> launcherProjectName_{};
        std::array<char, 512> launcherProjectLocation_{};
        std::array<char, 512> openProjectPath_{};
        std::filesystem::path recentProjectsFile_{};
        std::vector<std::filesystem::path> recentProjects_{};
        Neo::Core::Project currentProject_{};
        int selectedSceneNode_ = -1;
        int selectionPivotSceneNode_ = -1;
        int selectedContentItem_ = 0;
        std::array<char, 128> contentSearch_{};
        std::vector<std::pair<std::size_t, Neo::Core::AssetRecord>> visibleContentAssets_{};
        std::vector<bool> selectedSceneNodes_{ false, false, false };
        std::vector<SceneNodeState> sceneNodes_{
            SceneNodeState{ SceneNodeKind::EditorCamera, "Editor Camera", TransformState{ { 0.0f, 2.5f, -8.0f }, { -2.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } } },
            SceneNodeState{ SceneNodeKind::PhysicsFloor, "Physics Floor", TransformState{ { 0.0f, -1.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 200.0f, 2.0f, 200.0f } } },
            SceneNodeState{ SceneNodeKind::DynamicBox, "Dynamic Box", TransformState{ { 0.0f, 3.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } } }
        };
        std::vector<EditorUndoState> undoStack_{};
        bool sceneEditTransactionActive_ = false;
        TransformState playSessionDynamicBoxBackup_{ { 0.0f, 3.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } };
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

