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
#include <utility>
#include <vector>
#include <thread>

#include <Windows.h>
#include <d3d12.h>
#include <dxgi.h>
#include <dxgi1_6.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <imgui.h>
#include <imgui_impl_dx12.h>
#include <imgui_impl_win32.h>
#include <imgui_internal.h>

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
    constexpr UINT kRtvDescriptorCount = kFrameCount;
    constexpr UINT kImGuiDescriptorCount = 32;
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

    std::string FormatBytes(std::uintmax_t bytes)
    {
        constexpr std::array<const char*, 4> units{ "B", "KB", "MB", "GB" };
        double value = static_cast<double>(bytes);
        std::size_t unitIndex = 0;
        while (value >= 1024.0 && unitIndex + 1 < units.size())
        {
            value /= 1024.0;
            ++unitIndex;
        }

        char buffer[64];
        if (unitIndex == 0)
        {
            std::snprintf(buffer, sizeof(buffer), "%.0f %s", value, units[unitIndex]);
        }
        else
        {
            std::snprintf(buffer, sizeof(buffer), "%.1f %s", value, units[unitIndex]);
        }

        return buffer;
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

    struct TransformState
    {
        std::array<float, 3> position{ 0.0f, 0.0f, 0.0f };
        std::array<float, 3> rotation{ 0.0f, 0.0f, 0.0f };
        std::array<float, 3> scale{ 1.0f, 1.0f, 1.0f };
    };

    struct SceneNodeState
    {
        const char* name = "";
        const char* type = "";
        TransformState transform{};
        bool physicsDriven = false;
    };

    struct CameraState
    {
        std::array<float, 3> position{ 0.0f, 2.5f, -8.0f };
        float yawDegrees = 0.0f;
        float pitchDegrees = -2.0f;
        float moveSpeed = 7.5f;
        float lookSensitivity = 0.12f;
    };

    enum class AppMode
    {
        Launcher,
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

            const D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = GetCurrentRtvHandle();
            commandList_->OMSetRenderTargets(1, &rtvHandle, FALSE, nullptr);
            commandList_->ClearRenderTargetView(rtvHandle, clearColor_.data(), 0, nullptr);

            ImGui_ImplWin32_NewFrame();
            ImGui_ImplDX12_NewFrame();
            ImGui::NewFrame();
        }

        void EndFrame()
        {
            ImGui::Render();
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
                        physics_.Step(deltaSeconds);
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
            ActivateProject();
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
            ActivateProject();
            const std::string projectRoot = currentProject_.RootPath().generic_string();
            std::snprintf(openProjectPath_.data(), openProjectPath_.size(), "%s", projectRoot.c_str());
            return true;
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

            assetDatabase_.SetRoot(currentProject_.ContentPath());
            assetDatabase_.Refresh();
            LoadEditorState();
            UpdateWindowTitle();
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

            file << "selected=" << selectedSceneNode_ << '\n';
            file << "selectedContent=" << selectedContentItem_ << '\n';
            file << "contentDrawer=" << (contentDrawerOpen_ ? 1 : 0) << '\n';
            file << "contentSearch=" << contentSearch_.data() << '\n';
            file << "cameraPos=" << camera_.position[0] << ',' << camera_.position[1] << ',' << camera_.position[2] << '\n';
            file << "cameraYaw=" << camera_.yawDegrees << '\n';
            file << "cameraPitch=" << camera_.pitchDegrees << '\n';
            file << "contentCategory=" << static_cast<int>(contentCategory_) << '\n';
            file << "statsDisplayMode=" << static_cast<int>(statsDisplayMode_) << '\n';
            file << "sceneCount=" << sceneNodes_.size() << '\n';

            for (size_t i = 0; i < sceneNodes_.size(); ++i)
            {
                const SceneNodeState& node = sceneNodes_[i];
                file << "scene." << i << ".name=" << node.name << '\n';
                file << "scene." << i << ".type=" << node.type << '\n';
                file << "scene." << i << ".physics=" << (node.physicsDriven ? 1 : 0) << '\n';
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
                        selectedSceneNode_ = std::clamp(std::stoi(value), 0, static_cast<int>(sceneNodes_.size() - 1));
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
                        if (field == "physics")
                        {
                            node.physicsDriven = std::stoi(value) != 0;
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
            if (saveStatusTimer_ > 0.0f)
            {
                saveStatusTimer_ = std::max(0.0f, saveStatusTimer_ - deltaSeconds);
            }

            if (mode_ == AppMode::Launcher)
            {
                DrawLauncherWindow(deltaSeconds);
                return;
            }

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

            if (showDemoWindow_)
            {
                ImGui::ShowDemoWindow(&showDemoWindow_);
            }
        }

        void HandleEditorShortcuts()
        {
            const ImGuiIO& io = ImGui::GetIO();
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Space, false))
            {
                contentDrawerOpen_ = !contentDrawerOpen_;
                MarkProjectDirty();
            }

            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false))
            {
                SaveAll();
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

                SceneNodeState& node = sceneNodes_[static_cast<size_t>(selectedSceneNode_)];
                ImGui::Text("Name: %s", node.name);
                ImGui::Text("Type: %s", node.type);
                ImGui::Spacing();

                ImGui::TextDisabled("Transform");
                ImGui::Separator();

                ImGui::TextUnformatted("Position");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat3("##Position", node.transform.position.data(), 0.05f, -10000.0f, 10000.0f, "%.2f"))
                {
                    MarkProjectDirty();
                }
                ImGui::TextUnformatted("Rotation");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat3("##Rotation", node.transform.rotation.data(), 0.5f, -180.0f, 180.0f, "%.1f deg"))
                {
                    MarkProjectDirty();
                }
                ImGui::TextUnformatted("Scale");
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::DragFloat3("##Scale", node.transform.scale.data(), 0.01f, 0.01f, 1000.0f, "%.2f"))
                {
                    MarkProjectDirty();
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::TextDisabled("Notes");
                ImGui::PushTextWrapPos();
                ImGui::TextWrapped("These values will drive model placement and editor gizmos.");
                ImGui::TextWrapped("Camera controls stay in the viewport: hold RMB and use WASD.");
                ImGui::PopTextWrapPos();

                if (node.physicsDriven)
                {
                    const RVec3 boxPosition = physics_.GetDynamicBoxPosition();
                    const Vec3 boxVelocity = physics_.GetDynamicBoxVelocity();

                    ImGui::Spacing();
                    ImGui::Separator();
                    ImGui::TextDisabled("Physics Snapshot");
                    ImGui::Text("Position: %.2f, %.2f, %.2f",
                        static_cast<double>(boxPosition.GetX()),
                        static_cast<double>(boxPosition.GetY()),
                        static_cast<double>(boxPosition.GetZ()));
                    ImGui::Text("Velocity: %.2f, %.2f, %.2f",
                        static_cast<double>(boxVelocity.GetX()),
                        static_cast<double>(boxVelocity.GetY()),
                        static_cast<double>(boxVelocity.GetZ()));
                }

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
            ImGui::TextDisabled("Viewport");
            ImGui::SameLine();
            ImGui::TextUnformatted("Scene View");
            ImGui::SameLine();
            ImGui::TextDisabled(" | DX12 + Jolt preview");
            ImGui::SameLine();
            if (ImGui::SmallButton("Save"))
            {
                SaveAll();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Stats"))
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
            if (ImGui::SmallButton("Launcher"))
            {
                requestLauncher = true;
            }
            ImGui::SameLine();
            const char* saveLabel = projectDirty_ ? "Unsaved*" : "Saved";
            ImGui::TextDisabled("%s", saveStatusTimer_ > 0.0f ? saveStatusMessage_.c_str() : saveLabel);
            ImGui::Separator();

            const ImVec2 canvasPos = ImGui::GetCursorScreenPos();
            ImVec2 canvasSize = ImGui::GetContentRegionAvail();
            canvasSize.x = std::max(canvasSize.x, 16.0f);
            canvasSize.y = std::max(canvasSize.y, 16.0f);

            ImGui::InvisibleButton("##ViewportCanvas", canvasSize);
            const bool viewportHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
            UpdateViewportCamera(deltaSeconds, viewportHovered);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            const ImU32 bgTop = IM_COL32(13, 18, 25, 255);
            const ImU32 bgBottom = IM_COL32(7, 10, 14, 255);
            const ImU32 grid = IM_COL32(48, 60, 74, 110);
            const ImU32 accent = IM_COL32(82, 192, 230, 255);
            const ImU32 text = IM_COL32(226, 233, 239, 255);
            const ImU32 subtle = IM_COL32(144, 159, 170, 255);

            drawList->AddRectFilledMultiColor(
                canvasPos,
                ImVec2(canvasPos.x + canvasSize.x, canvasPos.y + canvasSize.y),
                bgTop,
                bgTop,
                bgBottom,
                bgBottom);

            for (float x = 0.0f; x < canvasSize.x; x += 64.0f)
            {
                drawList->AddLine(
                    ImVec2(canvasPos.x + x, canvasPos.y),
                    ImVec2(canvasPos.x + x, canvasPos.y + canvasSize.y),
                    grid,
                    1.0f);
            }

            for (float y = 0.0f; y < canvasSize.y; y += 64.0f)
            {
                drawList->AddLine(
                    ImVec2(canvasPos.x, canvasPos.y + y),
                    ImVec2(canvasPos.x + canvasSize.x, canvasPos.y + y),
                    grid,
                    1.0f);
            }

            drawList->AddRect(canvasPos, ImVec2(canvasPos.x + canvasSize.x, canvasPos.y + canvasSize.y), IM_COL32(72, 88, 104, 160), 10.0f, 0, 1.0f);
            drawList->AddText(ImVec2(canvasPos.x + 16.0f, canvasPos.y + 16.0f), accent, "Game View");
            drawList->AddText(
                ImVec2(canvasPos.x + 16.0f, canvasPos.y + 42.0f),
                text,
                "Central viewport placeholder for the renderer and scene graph.");

            const ImVec2 controlsSize(258.0f, 76.0f);
            const ImVec2 controlsPos(
                std::max(canvasPos.x + 16.0f, canvasPos.x + canvasSize.x - controlsSize.x - 16.0f),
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
            ImGui::Separator();

            if (ImGui::BeginChild("##OutlinerList", ImVec2(0.0f, 0.0f), false))
            {
                for (size_t i = 0; i < sceneNodes_.size(); ++i)
                {
                    ImGui::PushID(static_cast<int>(i));
                    const bool selected = selectedSceneNode_ == static_cast<int>(i);
                    if (ImGui::Selectable(sceneNodes_[i].name, selected, ImGuiSelectableFlags_AllowDoubleClick))
                    {
                        selectedSceneNode_ = static_cast<int>(i);
                        MarkProjectDirty();
                    }
                    if (selected)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                    ImGui::PopID();
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::TextDisabled("Details");
                const SceneNodeState& node = sceneNodes_[static_cast<size_t>(selectedSceneNode_)];
                ImGui::Text("Selected: %s", node.name);
                ImGui::Text("Kind: %s", node.type);
                ImGui::Text("Transform: editable in Inspector");

                if (node.physicsDriven)
                {
                    const RVec3 boxPosition = physics_.GetDynamicBoxPosition();
                    const Vec3 boxVelocity = physics_.GetDynamicBoxVelocity();
                    ImGui::Text("Physics body active");
                    ImGui::Text("Position: %.2f, %.2f, %.2f", static_cast<double>(boxPosition.GetX()), static_cast<double>(boxPosition.GetY()), static_cast<double>(boxPosition.GetZ()));
                    ImGui::Text("Velocity: %.2f, %.2f, %.2f", static_cast<double>(boxVelocity.GetX()), static_cast<double>(boxVelocity.GetY()), static_cast<double>(boxVelocity.GetZ()));
                }
            }
            ImGui::EndChild();
            ImGui::End();
        }

        void UpdateViewportCamera(float deltaSeconds, bool viewportHovered)
        {
            if (!viewportHovered)
            {
                return;
            }

            ImGuiIO& io = ImGui::GetIO();
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Right))
            {
                return;
            }

            camera_.yawDegrees += io.MouseDelta.x * camera_.lookSensitivity;
            camera_.pitchDegrees = std::clamp(camera_.pitchDegrees - io.MouseDelta.y * camera_.lookSensitivity, -89.0f, 89.0f);

            const bool fastMove = ImGui::IsKeyDown(ImGuiKey_LeftShift) || ImGui::IsKeyDown(ImGuiKey_RightShift);
            const bool slowMove = ImGui::IsKeyDown(ImGuiKey_LeftAlt) || ImGui::IsKeyDown(ImGuiKey_RightAlt);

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
            Vec3f right = Cross(worldUp, forward);
            right = Normalize(right);
            const Vec3f up = Normalize(Cross(forward, right));

            Vec3f movement{};
            if (ImGui::IsKeyDown(ImGuiKey_W))
            {
                movement += forward;
            }
            if (ImGui::IsKeyDown(ImGuiKey_S))
            {
                movement -= forward;
            }
            if (ImGui::IsKeyDown(ImGuiKey_D))
            {
                movement += right;
            }
            if (ImGui::IsKeyDown(ImGuiKey_A))
            {
                movement -= right;
            }
            if (ImGui::IsKeyDown(ImGuiKey_E))
            {
                movement += up;
            }
            if (ImGui::IsKeyDown(ImGuiKey_Q))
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

                const bool hasSelection = selectedContentItem_ < static_cast<int>(assetDatabase_.EntryCount());
                if (!hasSelection && assetDatabase_.EntryCount() > 0)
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
                    ImGui::TextDisabled("Assets: %zu", assetDatabase_.EntryCount());
                    ImGui::SameLine();
                    ImGui::TextDisabled("|");
                    ImGui::SameLine();
                    ImGui::TextDisabled("Pending: %llu", static_cast<unsigned long long>(assetDatabase_.PendingLoads()));
                    ImGui::SameLine();
                    ImGui::TextDisabled("|");
                    ImGui::SameLine();
                    ImGui::TextDisabled("Right-click empty space for import.");

                    ImGui::Spacing();

                    auto containsCaseInsensitive = [](const char* text, const char* query)
                    {
                        if (query[0] == '\0')
                        {
                            return true;
                        }

                        const char* textBegin = text;
                        const char* textEnd = text + std::strlen(text);
                        const char* queryBegin = query;
                        const char* queryEnd = query + std::strlen(query);

                        auto toLower = [](char ch)
                        {
                            return static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                        };

                        const auto found = std::search(textBegin, textEnd, queryBegin, queryEnd,
                            [toLower](char lhs, char rhs)
                            {
                                return toLower(lhs) == toLower(rhs);
                            });
                        return found != textEnd;
                    };

                    std::vector<std::pair<std::size_t, Neo::Core::AssetRecord>> visibleAssets;
                    const std::string queryText = contentSearch_.data();
                    assetDatabase_.VisitEntries([&](const Neo::Core::AssetRecord& asset, std::size_t index)
                    {
                        if (!MatchesContentCategory(asset, contentCategory_))
                        {
                            return;
                        }

                        const bool matches =
                            containsCaseInsensitive(asset.fileName.c_str(), queryText.c_str()) ||
                            containsCaseInsensitive(asset.relativePath.c_str(), queryText.c_str()) ||
                            containsCaseInsensitive(asset.type.c_str(), queryText.c_str());
                        if (!matches)
                        {
                            return;
                        }

                        visibleAssets.emplace_back(index, asset);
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
                    ImGui::TextDisabled("(%zu visible)", visibleAssets.size());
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

                    if (visibleAssets.empty())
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

                        for (std::size_t i = 0; i < visibleAssets.size(); ++i)
                        {
                            const std::size_t index = visibleAssets[i].first;
                            const Neo::Core::AssetRecord& asset = visibleAssets[i].second;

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

                            const std::string sizeText = FormatBytes(asset.sizeBytes);
                            drawList->AddText(ImVec2(min.x + 10.0f, min.y + 52.0f), subtle, sizeText.c_str());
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
        bool contentDrawerOpen_ = false;
        bool projectDirty_ = false;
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
        int selectedSceneNode_ = 0;
        int selectedContentItem_ = 0;
        std::array<char, 128> contentSearch_{};
        std::array<SceneNodeState, 5> sceneNodes_{{
            SceneNodeState{ "Main Camera", "Camera", TransformState{ { 0.0f, 2.5f, -8.0f }, { -5.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } }, false },
            SceneNodeState{ "Directional Light", "Light", TransformState{ { 4.0f, 8.0f, -2.0f }, { 45.0f, -35.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } }, false },
            SceneNodeState{ "Terrain Chunk 01", "Terrain", TransformState{ { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 64.0f, 1.0f, 64.0f } }, false },
            SceneNodeState{ "Static Floor", "Static Mesh", TransformState{ { 0.0f, -1.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 200.0f, 1.0f, 200.0f } }, false },
            SceneNodeState{ "Dynamic Box", "Physics Body", TransformState{ { 0.0f, 3.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } }, true }
        }};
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

