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

            void AllocateRange(UINT count, D3D12_CPU_DESCRIPTOR_HANDLE* outCpu, D3D12_GPU_DESCRIPTOR_HANDLE* outGpu)
            {
                if (count == 0 || count > allocated_.size())
                {
                    throw std::runtime_error("Invalid SRV descriptor range size.");
                }

                UINT first = std::numeric_limits<UINT>::max();
                for (UINT candidate = 0; candidate + count <= static_cast<UINT>(allocated_.size()); ++candidate)
                {
                    bool available = true;
                    for (UINT offset = 0; offset < count; ++offset)
                    {
                        if (allocated_[candidate + offset])
                        {
                            available = false;
                            break;
                        }
                    }

                    if (available)
                    {
                        first = candidate;
                        break;
                    }
                }

                if (first == std::numeric_limits<UINT>::max())
                {
                    throw std::runtime_error("SRV descriptor heap does not have a contiguous free range.");
                }

                for (UINT offset = 0; offset < count; ++offset)
                {
                    allocated_[first + offset] = true;
                }

                freeList_.erase(
                    std::remove_if(
                        freeList_.begin(),
                        freeList_.end(),
                        [&](UINT index)
                        {
                            return index >= first && index < first + count;
                        }),
                    freeList_.end());

                *outCpu = heap_->GetCPUDescriptorHandleForHeapStart();
                *outGpu = heap_->GetGPUDescriptorHandleForHeapStart();
                outCpu->ptr += static_cast<SIZE_T>(first) * static_cast<SIZE_T>(descriptorSize_);
                outGpu->ptr += static_cast<UINT64>(first) * static_cast<UINT64>(descriptorSize_);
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

            void FreeRange(D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle, UINT count)
            {
                if (heap_ == nullptr || descriptorSize_ == 0 || count == 0)
                {
                    return;
                }

                const D3D12_CPU_DESCRIPTOR_HANDLE heapStart = heap_->GetCPUDescriptorHandleForHeapStart();
                if (cpuHandle.ptr < heapStart.ptr)
                {
                    return;
                }

                const SIZE_T offset = cpuHandle.ptr - heapStart.ptr;
                const UINT first = static_cast<UINT>(offset / descriptorSize_);
                for (UINT index = first; index < first + count && index < allocated_.size(); ++index)
                {
                    if (allocated_[index])
                    {
                        allocated_[index] = false;
                        freeList_.push_back(index);
                    }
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
            float prevViewProj[16]{};
            float viewportSize[4]{};
            float postProcess[4]{};
        };

        struct TemporalResolveConstants
        {
            float resolution[4]{};
            float jitter[2]{};
            std::uint32_t frameNumber = 0;
            std::uint32_t debugFlags = 0;
            float tuning[8]{};
        };

        struct MatrixConstants
        {
            float matrix[16]{};
        };

        struct ObjectConstants
        {
            float model[16]{};
            float prevModel[16]{};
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
            sceneColorTexture_.Reset();
            sceneDepthTexture_.Reset();
            for (auto& linearDepthTexture : sceneLinearDepthTextures_)
            {
                linearDepthTexture.Reset();
            }
            sceneGBufferAlbedoTexture_.Reset();
            sceneGBufferNormalTexture_.Reset();
            sceneGBufferMaterialTexture_.Reset();
            sceneVelocityTexture_.Reset();
            for (auto& temporalTexture : sceneTemporalTextures_)
            {
                temporalTexture.Reset();
            }
            sceneFrameConstantBuffer_.Reset();
            sceneObjectConstantBuffer_.Reset();
            sceneLightingConstantBuffer_.Reset();
            sceneTemporalConstantBuffer_.Reset();
            sceneCameraVelocityConstantBuffer_.Reset();
            sceneTemporalConstantBufferMapped_ = nullptr;
            sceneTemporalConstantBufferCapacity_ = 0;
            sceneCameraVelocityConstantBufferMapped_ = nullptr;
            sceneCameraVelocityConstantBufferCapacity_ = 0;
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
            cachedViewProjValid_ = false;
            ResetTemporalHistory();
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
            bool showEditorOverlays,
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
            // Camera/transform changes do NOT require re-running EnsureSceneAssets â€” doing so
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
                || sceneLinearDepthTextures_[0] == nullptr
                || sceneLinearDepthTextures_[1] == nullptr
                || sceneGBufferAlbedoTexture_ == nullptr
                || sceneGBufferNormalTexture_ == nullptr
                || sceneGBufferMaterialTexture_ == nullptr
                || sceneVelocityTexture_ == nullptr
                || sceneTemporalTextures_[0] == nullptr
                || sceneTemporalTextures_[1] == nullptr)
            {
                return;
            }

            const Vec3f cameraPosition{ camera.position[0], camera.position[1], camera.position[2] };
            const Vec3f cameraForward = GetCameraForward(camera.yawDegrees, camera.pitchDegrees);
            const Vec3f cameraTarget = cameraPosition + cameraForward;
            const Mat4f viewMatrix = LookAtLH(cameraPosition, cameraTarget, Vec3f{ 0.0f, 1.0f, 0.0f });
            const Mat4f projectionMatrix = PerspectiveFovLHReverseZ(65.0f, static_cast<float>(sceneWidth_) / static_cast<float>(sceneHeight_), 0.1f, 500.0f);
            const SceneNodeState* activePostProcessVolume = nullptr;
            for (const SceneNodeState& node : sceneNodes)
            {
                if (node.kind != SceneNodeKind::PostProcessVolume)
                {
                    continue;
                }

                if (node.postProcess.unbound)
                {
                    activePostProcessVolume = &node;
                    break;
                }

                const Mat4f volumeModel = ComposeTransform(node.transform);
                const Mat4f inverseVolumeModel = InverseMatrix(volumeModel);
                Vec3f localCameraPosition{};
                if (TryExtractHomogeneousPoint3(TransformPoint(cameraPosition, inverseVolumeModel), localCameraPosition)
                    && cubeMeshBounds_.valid
                    && localCameraPosition.x >= cubeMeshBounds_.min.x && localCameraPosition.x <= cubeMeshBounds_.max.x
                    && localCameraPosition.y >= cubeMeshBounds_.min.y && localCameraPosition.y <= cubeMeshBounds_.max.y
                    && localCameraPosition.z >= cubeMeshBounds_.min.z && localCameraPosition.z <= cubeMeshBounds_.max.z)
                {
                    activePostProcessVolume = &node;
                    break;
                }
            }

            const PostProcessVolumeState activeVolumeSettings = activePostProcessVolume != nullptr ? activePostProcessVolume->postProcess : PostProcessVolumeState{};
            const bool postProcessVolumeActive = activePostProcessVolume != nullptr;
            const bool useTemporalAA = activeVolumeSettings.taaEnabled;
            // Softly compress authored exposure so tiny edits around 1.0 are less twitchy.
            const float exposure = postProcessVolumeActive ? std::sqrt(std::max(activeVolumeSettings.exposure, 0.0f)) : 1.0f;
            const std::uint32_t s_FrameIndex = static_cast<std::uint32_t>(taaFrameIndex_);
            const std::uint32_t s_FrameIndexMod2 = s_FrameIndex % 2u;
            static constexpr std::array<std::array<float, 2>, 16> Halton23_16
            {
                std::array<float, 2>{ 0.0f, 0.0f },
                std::array<float, 2>{ 0.5f, 0.333333f },
                std::array<float, 2>{ 0.25f, 0.666667f },
                std::array<float, 2>{ 0.75f, 0.111111f },
                std::array<float, 2>{ 0.125f, 0.444444f },
                std::array<float, 2>{ 0.625f, 0.777778f },
                std::array<float, 2>{ 0.375f, 0.222222f },
                std::array<float, 2>{ 0.875f, 0.555556f },
                std::array<float, 2>{ 0.0625f, 0.888889f },
                std::array<float, 2>{ 0.562500f, 0.037037f },
                std::array<float, 2>{ 0.3125f, 0.37037f },
                std::array<float, 2>{ 0.8125f, 0.703704f },
                std::array<float, 2>{ 0.1875f, 0.148148f },
                std::array<float, 2>{ 0.6875f, 0.481481f },
                std::array<float, 2>{ 0.4375f, 0.814815f },
                std::array<float, 2>{ 0.9375f, 0.259259f }
            };
            static constexpr std::array<std::array<float, 2>, 16> BlueNoise_16
            {
                std::array<float, 2>{ 1.5f, 0.59375f },
                std::array<float, 2>{ 1.21875f, 1.375f },
                std::array<float, 2>{ 1.6875f, 1.90625f },
                std::array<float, 2>{ 0.375f, 0.84375f },
                std::array<float, 2>{ 1.125f, 1.875f },
                std::array<float, 2>{ 0.71875f, 1.65625f },
                std::array<float, 2>{ 1.9375f, 0.71875f },
                std::array<float, 2>{ 0.65625f, 0.125f },
                std::array<float, 2>{ 0.90625f, 0.9375f },
                std::array<float, 2>{ 1.65625f, 1.4375f },
                std::array<float, 2>{ 0.5f, 1.28125f },
                std::array<float, 2>{ 0.21875f, 0.0625f },
                std::array<float, 2>{ 1.843750f, 0.312500f },
                std::array<float, 2>{ 1.09375f, 0.5625f },
                std::array<float, 2>{ 0.0625f, 1.21875f },
                std::array<float, 2>{ 0.28125f, 1.65625f }
            };
            if (useTemporalAA)
            {
                const bool ITAA_PreferBluenoise = activeVolumeSettings.taaPreferBlueNoise;
                float Scale = 1.0f;
                const std::array<float, 2>* Offset = nullptr;
                const bool supportVRS = sceneVrs1Supported_;
                if (ITAA_PreferBluenoise && supportVRS)
                {
                    Scale = supportVRS && sceneVrs1AdditionalRatesSupported_ ? 2.0f : 1.0f;
                    Offset = &BlueNoise_16[static_cast<std::size_t>(s_FrameIndex % BlueNoise_16.size())];
                }
                else
                {
                    Scale = supportVRS ? (sceneVrs1AdditionalRatesSupported_ ? 4.0f : 2.0f) : 1.0f;
                    Offset = &Halton23_16[static_cast<std::size_t>(s_FrameIndex % Halton23_16.size())];
                }

                taaJitterDeltaX_ = taaJitterX_ - (*Offset)[0] * Scale;
                taaJitterDeltaY_ = taaJitterY_ - (*Offset)[1] * Scale;
                taaJitterX_ = (*Offset)[0] * Scale;
                taaJitterY_ = (*Offset)[1] * Scale;
            }
            else
            {
                taaJitterDeltaX_ = taaJitterX_ - 0.5f;
                taaJitterDeltaY_ = taaJitterY_ - 0.5f;
                taaJitterX_ = 0.5f;
                taaJitterY_ = 0.5f;
            }

            const Mat4f viewProj = Multiply(projectionMatrix, viewMatrix);
            const Mat4f previousViewProj = cachedViewProjValid_ ? cachedViewProj_ : viewProj;
            cachedInverseViewProj_ = InverseMatrix(viewProj);
            cachedInverseViewProjCameraPosition_ = camera.position;
            cachedInverseViewProjYaw_ = camera.yawDegrees;
            cachedInverseViewProjPitch_ = camera.pitchDegrees;
            cachedInverseViewProjWidth_ = sceneWidth_;
            cachedInverseViewProjHeight_ = sceneHeight_;
            cachedInverseViewProjValid_ = true;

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
            const std::array<float, 4> zeroVelocityColor = MakeColor(0.0f, 0.0f, 0.0f, 0.0f);

            std::vector<TransformState> currentNodeDisplayTransforms(sceneNodes.size());
            std::vector<bool> currentNodeDisplayTransformsValid(sceneNodes.size(), false);
            auto nodeDisplayTransform = [&](std::size_t index, const SceneNodeState& node) -> TransformState
                {
                    if (index < currentNodeDisplayTransformsValid.size() && currentNodeDisplayTransformsValid[index])
                    {
                        return currentNodeDisplayTransforms[index];
                    }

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
                    if (index < currentNodeDisplayTransforms.size())
                    {
                        currentNodeDisplayTransforms[index] = transform;
                        currentNodeDisplayTransformsValid[index] = true;
                    }
                    return transform;
                };
            auto resolveNodeDisplayTransforms = [&]() -> const std::vector<TransformState>&
                {
                    for (std::size_t index = 0; index < sceneNodes.size(); ++index)
                    {
                        (void)nodeDisplayTransform(index, sceneNodes[index]);
                    }
                    return currentNodeDisplayTransforms;
                };

            bool lineScratchValid = !cachedSceneLineScratch_.empty()
                && (cachedLineScratchEpoch_ == sceneDependencyEpoch_)
                && (cachedLineScratchViewportMode_ == viewportMode)
                && (cachedLineScratchShowEditorOverlays_ == showEditorOverlays)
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

                    const TransformState currentTransform = nodeDisplayTransform(ci, n);
                    if (c.transform.position != currentTransform.position
                        || c.transform.rotation != currentTransform.rotation
                        || c.transform.scale != currentTransform.scale)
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

            auto makeObjectConstants = [&](const TransformState& transform, const TransformState& previousTransform)
                {
                    ObjectConstants constants{};
                    ToColumnMajorMatrix(ComposeTransform(transform), constants.model);
                    ToColumnMajorMatrix(ComposeTransform(previousTransform), constants.prevModel);
                    ToColumnMajorMatrix(ComposeNormalTransform(transform), constants.normalMatrix);
                    return constants;
                };

            constexpr int kGridExtent = 48;
            constexpr int kGridStep = 1;
            constexpr float kGridHeight = 0.015f;
            if (showEditorOverlays && !lineScratchValid)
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
                auto getPreviousTransform = [&]() -> const TransformState&
                    {
                        if (i < cachedGeometryNodeStates_.size())
                        {
                            return cachedGeometryNodeStates_[i].transform;
                        }
                        return getRenderTransform();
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
                        drawItem.constants = makeObjectConstants(getRenderTransform(), getPreviousTransform());
                        cachedGeometryDrawItems_.push_back(drawItem);
                    }
                    if (showEditorOverlays && selected && !lineScratchValid)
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
                        drawItem.constants = makeObjectConstants(getRenderTransform(), getPreviousTransform());
                        cachedGeometryDrawItems_.push_back(drawItem);
                    }
                    if (showEditorOverlays && selected && !lineScratchValid)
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
                        drawItem.constants = makeObjectConstants(getRenderTransform(), getPreviousTransform());
                        cachedGeometryDrawItems_.push_back(drawItem);
                    }
                    if (showEditorOverlays && selected && !lineScratchValid)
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

                                    drawItem.constants = makeObjectConstants(getRenderTransform(), getPreviousTransform());
                                    cachedGeometryDrawItems_.push_back(drawItem);
                                }
                            }
                        }
                    }
                    break;
                }

                case SceneNodeKind::PostProcessVolume:
                    if (showEditorOverlays && !lineScratchValid)
                    {
                        AppendWireBounds(sceneLineScratch_, cubeMeshBounds_, getModelMatrix(), viewProj, selected ? selectionColor : boxColor);
                    }
                    break;

                case SceneNodeKind::SceneCamera:
                    if (showEditorOverlays && !lineScratchValid)
                    {
                        AppendCameraGlyph(sceneLineScratch_, getRenderTransform(), viewProj, selected ? selectionColor : cameraColor);
                    }
                    break;

                case SceneNodeKind::DirectionalLight:
                    addDirectionalLight(node, getRenderTransform());
                    if (showEditorOverlays && !lineScratchValid)
                    {
                        AppendDirectionalLightGlyph(sceneLineScratch_, getRenderTransform(), viewProj, selected ? selectionColor : directionalLightColor);
                    }
                    break;

                case SceneNodeKind::PointLight:
                    addPointLight(node, getRenderTransform());
                    if (showEditorOverlays && !lineScratchValid)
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
                    if (showEditorOverlays && !lineScratchValid)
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
                    if (showEditorOverlays && !lineScratchValid)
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
                cachedLineScratchShowEditorOverlays_ = showEditorOverlays;
            }

            if (drawItemsValid && objectConstantsDirty)
            {
                for (GeometryDrawItem& drawItem : cachedGeometryDrawItems_)
                {
                    if (drawItem.sceneNodeIndex >= sceneNodes.size())
                    {
                        continue;
                    }

                    const TransformState currentTransform = nodeDisplayTransform(drawItem.sceneNodeIndex, sceneNodes[drawItem.sceneNodeIndex]);
                    const TransformState previousTransform = drawItem.sceneNodeIndex < cachedGeometryNodeStates_.size()
                        ? cachedGeometryNodeStates_[drawItem.sceneNodeIndex].transform
                        : currentTransform;
                    drawItem.constants = makeObjectConstants(currentTransform, previousTransform);
                }
                UpdateCachedGeometryNodeTransforms(sceneNodes, resolveNodeDisplayTransforms());
            }

            if (!drawItemsValid)
            {
                cachedGeometryDrawItemsEpoch_ = sceneDependencyEpoch_;
                cachedGeometryDrawItemsValid_ = true;
                UpdateCachedGeometryNodeState(sceneNodes, resolveNodeDisplayTransforms());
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
            sceneFrameConstants.cameraPosition[3] = taaHistoryValid_ ? 1.0f : 0.0f;
            ToColumnMajorMatrix(previousViewProj, sceneFrameConstants.prevViewProj);
            sceneFrameConstants.viewportSize[0] = static_cast<float>(sceneWidth_);
            sceneFrameConstants.viewportSize[1] = static_cast<float>(sceneHeight_);
            sceneFrameConstants.viewportSize[2] = sceneWidth_ > 0 ? 1.0f / static_cast<float>(sceneWidth_) : 0.0f;
            sceneFrameConstants.viewportSize[3] = sceneHeight_ > 0 ? 1.0f / static_cast<float>(sceneHeight_) : 0.0f;
            sceneFrameConstants.postProcess[0] = exposure;
            sceneFrameConstants.postProcess[1] = useTemporalAA ? 1.0f : 0.0f;
            sceneFrameConstants.postProcess[2] = postProcessVolumeActive ? 1.0f : 0.0f;
            sceneFrameConstants.postProcess[3] = 500.0f;

            TemporalResolveConstants temporalResolveConstants{};
            temporalResolveConstants.resolution[0] = static_cast<float>(sceneWidth_);
            temporalResolveConstants.resolution[1] = static_cast<float>(sceneHeight_);
            temporalResolveConstants.resolution[2] = sceneWidth_ > 0 ? 1.0f / static_cast<float>(sceneWidth_) : 0.0f;
            temporalResolveConstants.resolution[3] = sceneHeight_ > 0 ? 1.0f / static_cast<float>(sceneHeight_) : 0.0f;
            temporalResolveConstants.jitter[0] = taaJitterDeltaX_;
            temporalResolveConstants.jitter[1] = taaJitterDeltaY_;
            temporalResolveConstants.frameNumber = s_FrameIndexMod2;
            temporalResolveConstants.debugFlags =
                (activeVolumeSettings.taaAllowLongestVelocityVector ? 1u : 0u) << 6 |
                (activeVolumeSettings.taaAllowNeighbourhoodSampling ? 1u : 0u) << 5 |
                (activeVolumeSettings.taaAllowYCoCg ? 1u : 0u) << 4 |
                (activeVolumeSettings.taaAllowVarianceClipping ? 1u : 0u) << 3 |
                (activeVolumeSettings.taaAllowBicubicFilter ? 1u : 0u) << 2 |
                (activeVolumeSettings.taaAllowDepthThreshold ? 1u : 0u) << 1;
            temporalResolveConstants.tuning[0] = activeVolumeSettings.taaMinVarianceGamma;
            temporalResolveConstants.tuning[1] = activeVolumeSettings.taaMaxVarianceGamma;
            temporalResolveConstants.tuning[2] = activeVolumeSettings.taaVarianceIntersectionMaxT;
            temporalResolveConstants.tuning[3] = activeVolumeSettings.taaDepthDifference;
            temporalResolveConstants.tuning[4] = activeVolumeSettings.taaVelocityRejectionPixels;
            temporalResolveConstants.tuning[5] = activeVolumeSettings.taaPreviousDepthBias;
            temporalResolveConstants.tuning[6] = activeVolumeSettings.taaBicubicFilterSharpness;

            const float rcpHalfDimX = 2.0f / static_cast<float>(sceneWidth_);
            const float rcpHalfDimY = 2.0f / static_cast<float>(sceneHeight_);
            const float rcpZMagic = 0.1f / (500.0f - 0.1f);
            Mat4f velocityPreMult{};
            velocityPreMult.m[0][0] = rcpHalfDimX;
            velocityPreMult.m[0][3] = -1.0f;
            velocityPreMult.m[1][1] = -rcpHalfDimY;
            velocityPreMult.m[1][3] = 1.0f;
            velocityPreMult.m[2][2] = rcpZMagic;
            velocityPreMult.m[2][3] = -rcpZMagic;
            velocityPreMult.m[3][3] = 1.0f;

            Mat4f velocityPostMult{};
            velocityPostMult.m[0][0] = 1.0f / rcpHalfDimX;
            velocityPostMult.m[0][3] = 1.0f / rcpHalfDimX;
            velocityPostMult.m[1][1] = -1.0f / rcpHalfDimY;
            velocityPostMult.m[1][3] = 1.0f / rcpHalfDimY;
            velocityPostMult.m[2][2] = 1.0f;
            velocityPostMult.m[3][3] = 1.0f;

            const Mat4f reprojectionMatrix = Multiply(previousViewProj, InverseMatrix(viewProj));
            const Mat4f currentToPreviousPixel = Multiply(velocityPostMult, Multiply(reprojectionMatrix, velocityPreMult));
            MatrixConstants cameraVelocityConstants{};
            ToColumnMajorMatrix(currentToPreviousPixel, cameraVelocityConstants.matrix);

            EnsureConstantBufferCapacity(sceneFrameConstantBuffer_, sceneFrameConstantBufferMapped_, sceneFrameConstantBufferCapacity_, AlignConstantBufferSize(sizeof(SceneFrameConstants)));
            EnsureConstantBufferCapacity(sceneLightingConstantBuffer_, sceneLightingConstantBufferMapped_, sceneLightingConstantBufferCapacity_, AlignConstantBufferSize(sizeof(LightingConstants)));
            EnsureConstantBufferCapacity(sceneTemporalConstantBuffer_, sceneTemporalConstantBufferMapped_, sceneTemporalConstantBufferCapacity_, AlignConstantBufferSize(sizeof(TemporalResolveConstants)));
            EnsureConstantBufferCapacity(sceneCameraVelocityConstantBuffer_, sceneCameraVelocityConstantBufferMapped_, sceneCameraVelocityConstantBufferCapacity_, AlignConstantBufferSize(sizeof(MatrixConstants)));
            const UINT objectStride = AlignConstantBufferSize(sizeof(ObjectConstants));
            const UINT objectCapacityBytes = std::max<UINT>(1u, static_cast<UINT>(geometryDrawItems.size())) * objectStride;
            const bool objectConstantBufferRecreated = EnsureConstantBufferCapacity(sceneObjectConstantBuffer_, sceneObjectConstantBufferMapped_, sceneObjectConstantBufferCapacity_, objectCapacityBytes);

            std::memcpy(sceneFrameConstantBufferMapped_, &sceneFrameConstants, sizeof(sceneFrameConstants));
            std::memcpy(sceneLightingConstantBufferMapped_, &lightingConstants, sizeof(lightingConstants));
            std::memcpy(sceneTemporalConstantBufferMapped_, &temporalResolveConstants, sizeof(temporalResolveConstants));
            std::memcpy(sceneCameraVelocityConstantBufferMapped_, &cameraVelocityConstants, sizeof(cameraVelocityConstants));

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
            viewport.TopLeftX = taaJitterX_;
            viewport.TopLeftY = taaJitterY_;
            viewport.Width = static_cast<float>(sceneWidth_);
            viewport.Height = static_cast<float>(sceneHeight_);
            viewport.MinDepth = 0.0f;
            viewport.MaxDepth = 1.0f;
            D3D12_VIEWPORT fullScreenViewport = viewport;
            fullScreenViewport.TopLeftX = 0.0f;
            fullScreenViewport.TopLeftY = 0.0f;
            commandList_->RSSetViewports(1, &viewport);

            D3D12_RECT scissor{};
            scissor.left = 0;
            scissor.top = 0;
            scissor.right = static_cast<LONG>(sceneWidth_);
            scissor.bottom = static_cast<LONG>(sceneHeight_);
            commandList_->RSSetScissorRects(1, &scissor);

            const std::uint32_t Src = s_FrameIndexMod2;
            const std::uint32_t Dst = Src ^ 1u;
            const std::size_t temporalReadIndex = static_cast<std::size_t>(Src);
            const std::size_t temporalWriteIndex = static_cast<std::size_t>(Dst);

            const D3D12_RESOURCE_BARRIER geometryBarriers[] =
            {
                TransitionBarrier(sceneGBufferAlbedoTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                TransitionBarrier(sceneGBufferNormalTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                TransitionBarrier(sceneGBufferMaterialTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                TransitionBarrier(sceneVelocityTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                TransitionBarrier(sceneDepthTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE)
            };
            commandList_->ResourceBarrier(static_cast<UINT>(std::size(geometryBarriers)), geometryBarriers);

            const D3D12_CPU_DESCRIPTOR_HANDLE geometryRtvs[] =
            {
                sceneGBufferAlbedoRtv_,
                sceneGBufferNormalRtv_,
                sceneGBufferMaterialRtv_,
                sceneVelocityRtv_
            };
            commandList_->OMSetRenderTargets(static_cast<UINT>(std::size(geometryRtvs)), geometryRtvs, FALSE, &sceneDsvHandle_);
            commandList_->ClearRenderTargetView(sceneGBufferAlbedoRtv_, clearColor_.data(), 0, nullptr);
            commandList_->ClearRenderTargetView(sceneGBufferNormalRtv_, kClearNormal_.data(), 0, nullptr);
            commandList_->ClearRenderTargetView(sceneGBufferMaterialRtv_, kClearMaterial_.data(), 0, nullptr);
            commandList_->ClearRenderTargetView(sceneVelocityRtv_, zeroVelocityColor.data(), 0, nullptr);
            commandList_->ClearDepthStencilView(sceneDsvHandle_, D3D12_CLEAR_FLAG_DEPTH, 0.0f, 0, 0, nullptr);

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
                TransitionBarrier(sceneVelocityTexture_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneDepthTexture_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneLinearDepthTextures_[temporalReadIndex].Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
            };
            commandList_->ResourceBarrier(static_cast<UINT>(std::size(lightingBarriers)), lightingBarriers);

            const float zMagic = (500.0f - 0.1f) / 0.1f;
            commandList_->SetComputeRootSignature(sceneSsaoRootSignature_.Get());
            commandList_->SetPipelineState(sceneLinearizeDepthPso_.Get());
            commandList_->SetComputeRoot32BitConstants(0, 1, &zMagic, 0);
            commandList_->SetComputeRootConstantBufferView(1, sceneFrameConstantBuffer_->GetGPUVirtualAddress());
            commandList_->SetComputeRootDescriptorTable(2, sceneLinearizeDepthUavTableGpu_[temporalReadIndex]);
            commandList_->SetComputeRootDescriptorTable(3, sceneLinearizeDepthSrvTableGpu_);
            commandList_->Dispatch((sceneWidth_ + 15u) / 16u, (sceneHeight_ + 15u) / 16u, 1u);

            const D3D12_RESOURCE_BARRIER postLinearizeBarriers[] =
            {
                TransitionBarrier(sceneDepthTexture_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneLinearDepthTextures_[temporalReadIndex].Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneColorTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET)
            };
            commandList_->ResourceBarrier(static_cast<UINT>(std::size(postLinearizeBarriers)), postLinearizeBarriers);

            commandList_->RSSetViewports(1, &fullScreenViewport);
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

            if (useTemporalAA)
            {
                if (!taaHistoryValid_)
                {
                    const D3D12_RESOURCE_BARRIER clearTemporalBarriers[] =
                    {
                        TransitionBarrier(sceneTemporalTextures_[0].Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                        TransitionBarrier(sceneTemporalTextures_[1].Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET)
                    };
                    commandList_->ResourceBarrier(static_cast<UINT>(std::size(clearTemporalBarriers)), clearTemporalBarriers);
                    const std::array<float, 4> clearTemporalColor = MakeColor(0.0f, 0.0f, 0.0f, 0.0f);
                    commandList_->ClearRenderTargetView(sceneTemporalRtvs_[0], clearTemporalColor.data(), 0, nullptr);
                    commandList_->ClearRenderTargetView(sceneTemporalRtvs_[1], clearTemporalColor.data(), 0, nullptr);
                    const D3D12_RESOURCE_BARRIER restoreTemporalBarriers[] =
                    {
                        TransitionBarrier(sceneTemporalTextures_[0].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                        TransitionBarrier(sceneTemporalTextures_[1].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
                    };
                    commandList_->ResourceBarrier(static_cast<UINT>(std::size(restoreTemporalBarriers)), restoreTemporalBarriers);
                }

                const D3D12_RESOURCE_BARRIER temporalResolveBarriers[] =
                {
                    TransitionBarrier(sceneColorTexture_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                    TransitionBarrier(sceneTemporalTextures_[temporalReadIndex].Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                    TransitionBarrier(sceneLinearDepthTextures_[temporalWriteIndex].Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                    TransitionBarrier(sceneTemporalTextures_[temporalWriteIndex].Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
                };
                commandList_->ResourceBarrier(static_cast<UINT>(std::size(temporalResolveBarriers)), temporalResolveBarriers);

                const std::array<std::uint32_t, 4> zeroTemporalConstants{};
                commandList_->SetComputeRootSignature(sceneTemporalRootSignature_.Get());
                commandList_->SetPipelineState(sceneTemporalPso_.Get());
                commandList_->SetComputeRoot32BitConstants(0, static_cast<UINT>(zeroTemporalConstants.size()), zeroTemporalConstants.data(), 0);
                commandList_->SetComputeRootDescriptorTable(1, sceneTemporalHistorySrvTableGpu_[temporalReadIndex]);
                commandList_->SetComputeRootDescriptorTable(2, sceneTemporalUavTableGpu_[temporalWriteIndex]);
                commandList_->SetComputeRootConstantBufferView(3, sceneTemporalConstantBuffer_->GetGPUVirtualAddress());
                commandList_->Dispatch((sceneWidth_ + 7u) / 8u, (sceneHeight_ + 7u) / 8u, 1u);

                const D3D12_RESOURCE_BARRIER sharpenBarriers[] =
                {
                    TransitionBarrier(sceneTemporalTextures_[temporalWriteIndex].Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                    TransitionBarrier(sceneColorTexture_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
                };
                commandList_->ResourceBarrier(static_cast<UINT>(std::size(sharpenBarriers)), sharpenBarriers);

                const float Sharpness = activeVolumeSettings.taaSharpness;
                const std::array<float, 4> sharpenConstants{ 1.0f + Sharpness, 0.25f * Sharpness, 0.0f, 0.0f };
                commandList_->SetPipelineState(Sharpness >= 0.001f ? sceneTemporalSharpenPso_.Get() : sceneTemporalResolvePso_.Get());
                commandList_->SetComputeRoot32BitConstants(0, static_cast<UINT>(sharpenConstants.size()), sharpenConstants.data(), 0);
                commandList_->SetComputeRootDescriptorTable(1, sceneTemporalSharpenSrvTableGpu_[temporalWriteIndex]);
                commandList_->SetComputeRootDescriptorTable(2, sceneTemporalSceneColorUavTableGpu_);
                commandList_->SetComputeRootConstantBufferView(3, sceneTemporalConstantBuffer_->GetGPUVirtualAddress());
                commandList_->Dispatch((sceneWidth_ + 7u) / 8u, (sceneHeight_ + 7u) / 8u, 1u);

                const D3D12_RESOURCE_BARRIER temporalRestoreBarriers[] =
                {
                    TransitionBarrier(sceneVelocityTexture_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                    TransitionBarrier(sceneTemporalTextures_[temporalReadIndex].Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                    TransitionBarrier(sceneTemporalTextures_[temporalWriteIndex].Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                    TransitionBarrier(sceneColorTexture_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RENDER_TARGET),
                    TransitionBarrier(sceneDepthTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE),
                    TransitionBarrier(sceneLinearDepthTextures_[temporalReadIndex].Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                    TransitionBarrier(sceneLinearDepthTextures_[temporalWriteIndex].Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
                };
                commandList_->ResourceBarrier(static_cast<UINT>(std::size(temporalRestoreBarriers)), temporalRestoreBarriers);
            }
            else
            {
                const D3D12_RESOURCE_BARRIER restoreBarriers[] =
                {
                    TransitionBarrier(sceneVelocityTexture_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                    TransitionBarrier(sceneDepthTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE),
                    TransitionBarrier(sceneLinearDepthTextures_[temporalReadIndex].Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
                };
                commandList_->ResourceBarrier(static_cast<UINT>(std::size(restoreBarriers)), restoreBarriers);
            }

            const D3D12_CPU_DESCRIPTOR_HANDLE finalSceneRtv = sceneColorRtv_;
            commandList_->OMSetRenderTargets(1, &finalSceneRtv, FALSE, &sceneDsvHandle_);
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

            const D3D12_RESOURCE_BARRIER finalBarriers[] =
            {
                TransitionBarrier(sceneColorTexture_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneDepthTexture_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
            };
            commandList_->ResourceBarrier(static_cast<UINT>(std::size(finalBarriers)), finalBarriers);
            sceneTextureId_ = static_cast<ImTextureID>(sceneSrvGpu_.ptr);
            taaHistoryValid_ = useTemporalAA;
            cachedViewProj_ = viewProj;
            cachedViewProjValid_ = true;
            ++taaFrameIndex_;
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

        void ResetTemporalHistory()
        {
            ResetTemporalHistoryImpl();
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

        void ConfigureSceneVrsSupport()
        {
            sceneVrs1Supported_ = false;
            sceneVrs1AdditionalRatesSupported_ = false;
            sceneVrs1CanChange_ = false;

            D3D12_FEATURE_DATA_D3D12_OPTIONS6 options6{};
            if (device_ != nullptr
                && SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS6, &options6, sizeof(options6))))
            {
                sceneVrs1CanChange_ = options6.VariableShadingRateTier >= D3D12_VARIABLE_SHADING_RATE_TIER_1;
            }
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
                    ConfigureSceneVrsSupport();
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
            ConfigureSceneVrsSupport();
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
    float4x4 prevViewProj;
    float4 viewportSize;
    float4 postProcess;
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
    float4x4 prevViewProj;
    float4 viewportSize;
    float4 postProcess;
};

cbuffer ObjectConstants : register(b1)
{
    float4x4 model;
    float4x4 prevModel;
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
    float4 currentClipPosition : TEXCOORD4;
    float4 previousClipPosition : TEXCOORD5;
};

VSOutput main(VSInput input)
{
    VSOutput output;
    float4 worldPosition = mul(model, float4(input.position, 1.0));
    float4 previousWorldPosition = mul(prevModel, float4(input.position, 1.0));
    output.position = mul(viewProj, worldPosition);
    output.worldPosition = worldPosition.xyz;
    output.worldNormal = normalize(mul((float3x3)normalMatrix, input.normal));
    output.worldTangent = float4(normalize(mul((float3x3)normalMatrix, input.tangent.xyz)), input.tangent.w);
    output.uv = input.uv;
    output.currentClipPosition = output.position;
    output.previousClipPosition = mul(prevViewProj, previousWorldPosition);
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
    if (depth <= 0.00001)
    {
        if (lightCounts.z <= 0.0)
        {
            return float4(0.0, 0.0, 0.0, 1.0);
        }
        float3 skyWorld = ReconstructWorldPosition(input.uv, 0.0);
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

            auto compileShaderFile = [&](const char* fileName, const char* entryPoint, const char* target) -> CompiledShader
                {
                    std::string errorMessage;
                    const std::filesystem::path shaderPath = ResolveThirdPartyTaaShaderPath(fileName);
                    CompiledShader shader = CompileShaderFileDxil(shaderPath, entryPoint, target, &errorMessage);
                    if (shader.bytecode == nullptr)
                    {
                        throw std::runtime_error(errorMessage.empty() ? "Failed to compile third-party TAA shader." : errorMessage);
                    }
                    return shader;
                };

            const CompiledShader geometryVertexShader = compileShader(kGeometryVertexShaderSource, "EmbeddedGeometryVS", "main", "vs_6_6");
            const CompiledShader defaultGeometryPixelShader = compileShader(BuildMaterialPixelShaderSource(DefaultPbrShaderTemplate()), "EmbeddedDefaultMaterialPS", "main", "ps_6_6");
            const CompiledShader lineVertexShader = compileShader(kLineVertexShaderSource, "EmbeddedLineVS", "main", "vs_6_6");
            const CompiledShader linePixelShader = compileShader(kLinePixelShaderSource, "EmbeddedLinePS", "main", "ps_6_6");
            const CompiledShader lightingVertexShader = compileShader(kLightingVertexShaderSource, "EmbeddedLightingVS", "main", "vs_6_6");
            const CompiledShader lightingPixelShader = compileShader(kLightingPixelShaderSource, "EmbeddedLightingPS", "main", "ps_6_6");
            const CompiledShader temporalAAShader = compileShaderFile("TAAResolve.hlsl", "main", "cs_6_6");
            const CompiledShader temporalSharpenShader = compileShaderFile("SharpenTAACS.hlsl", "main", "cs_6_6");
            const CompiledShader temporalResolveShader = compileShaderFile("ResolveTAACS.hlsl", "main", "cs_6_6");
            const CompiledShader cameraVelocityShader = compileShaderFile("CameraVelocityCS.hlsl", "main", "cs_6_6");
            const CompiledShader linearizeDepthShader = compileShaderFile("LinearizeDepthCS.hlsl", "main", "cs_6_6");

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

            D3D12_DESCRIPTOR_RANGE temporalSrvs{};
            temporalSrvs.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            temporalSrvs.NumDescriptors = 10;
            temporalSrvs.BaseShaderRegister = 0;
            temporalSrvs.OffsetInDescriptorsFromTableStart = 0;

            D3D12_DESCRIPTOR_RANGE temporalUav{};
            temporalUav.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
            temporalUav.NumDescriptors = 10;
            temporalUav.BaseShaderRegister = 0;
            temporalUav.OffsetInDescriptorsFromTableStart = 0;

            D3D12_ROOT_PARAMETER temporalRootParameters[4]{};
            temporalRootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            temporalRootParameters[0].Constants.ShaderRegister = 0;
            temporalRootParameters[0].Constants.Num32BitValues = 4;
            temporalRootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            temporalRootParameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            temporalRootParameters[1].DescriptorTable.NumDescriptorRanges = 1;
            temporalRootParameters[1].DescriptorTable.pDescriptorRanges = &temporalSrvs;
            temporalRootParameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            temporalRootParameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            temporalRootParameters[2].DescriptorTable.NumDescriptorRanges = 1;
            temporalRootParameters[2].DescriptorTable.pDescriptorRanges = &temporalUav;
            temporalRootParameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            temporalRootParameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            temporalRootParameters[3].Descriptor.ShaderRegister = 1;
            temporalRootParameters[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

            D3D12_STATIC_SAMPLER_DESC temporalSamplers[2]{};
            temporalSamplers[0].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            temporalSamplers[0].AddressU = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            temporalSamplers[0].AddressV = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            temporalSamplers[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            temporalSamplers[0].BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
            temporalSamplers[0].ShaderRegister = 0;
            temporalSamplers[0].RegisterSpace = 0;
            temporalSamplers[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            temporalSamplers[0].ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            temporalSamplers[0].MinLOD = 0.0f;
            temporalSamplers[0].MaxLOD = D3D12_FLOAT32_MAX;
            temporalSamplers[1] = temporalSamplers[0];
            temporalSamplers[1].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
            temporalSamplers[1].ShaderRegister = 1;

            D3D12_ROOT_SIGNATURE_DESC temporalRootSignatureDesc{};
            temporalRootSignatureDesc.NumParameters = static_cast<UINT>(std::size(temporalRootParameters));
            temporalRootSignatureDesc.pParameters = temporalRootParameters;
            temporalRootSignatureDesc.NumStaticSamplers = static_cast<UINT>(std::size(temporalSamplers));
            temporalRootSignatureDesc.pStaticSamplers = temporalSamplers;
            temporalRootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

            ValidateShaderRootSignature(temporalAAShader, D3D12_SHADER_VISIBILITY_ALL, temporalRootSignatureDesc, "temporal aa root signature");
            ValidateShaderRootSignature(temporalSharpenShader, D3D12_SHADER_VISIBILITY_ALL, temporalRootSignatureDesc, "temporal sharpen root signature");
            ValidateShaderRootSignature(temporalResolveShader, D3D12_SHADER_VISIBILITY_ALL, temporalRootSignatureDesc, "temporal resolve root signature");

            ComPtr<ID3DBlob> temporalRootSignatureBlob;
            ComPtr<ID3DBlob> temporalRootSignatureError;
            ThrowIfFailed(
                D3D12SerializeRootSignature(&temporalRootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &temporalRootSignatureBlob, &temporalRootSignatureError),
                "Failed to serialize temporal aa root signature.");
            ThrowIfFailed(
                device_->CreateRootSignature(0, temporalRootSignatureBlob->GetBufferPointer(), temporalRootSignatureBlob->GetBufferSize(), IID_PPV_ARGS(&sceneTemporalRootSignature_)),
                "Failed to create temporal aa root signature.");

            D3D12_DESCRIPTOR_RANGE motionBlurUav{};
            motionBlurUav.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
            motionBlurUav.NumDescriptors = 8;
            motionBlurUav.BaseShaderRegister = 0;
            motionBlurUav.OffsetInDescriptorsFromTableStart = 0;

            D3D12_DESCRIPTOR_RANGE motionBlurSrv{};
            motionBlurSrv.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            motionBlurSrv.NumDescriptors = 8;
            motionBlurSrv.BaseShaderRegister = 0;
            motionBlurSrv.OffsetInDescriptorsFromTableStart = 0;

            D3D12_ROOT_PARAMETER motionBlurRootParameters[4]{};
            motionBlurRootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            motionBlurRootParameters[0].Constants.ShaderRegister = 0;
            motionBlurRootParameters[0].Constants.Num32BitValues = 4;
            motionBlurRootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            motionBlurRootParameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            motionBlurRootParameters[1].Descriptor.ShaderRegister = 1;
            motionBlurRootParameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            motionBlurRootParameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            motionBlurRootParameters[2].DescriptorTable.NumDescriptorRanges = 1;
            motionBlurRootParameters[2].DescriptorTable.pDescriptorRanges = &motionBlurUav;
            motionBlurRootParameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            motionBlurRootParameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            motionBlurRootParameters[3].DescriptorTable.NumDescriptorRanges = 1;
            motionBlurRootParameters[3].DescriptorTable.pDescriptorRanges = &motionBlurSrv;
            motionBlurRootParameters[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

            D3D12_STATIC_SAMPLER_DESC motionBlurSampler{};
            motionBlurSampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            motionBlurSampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            motionBlurSampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            motionBlurSampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            motionBlurSampler.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
            motionBlurSampler.ShaderRegister = 0;
            motionBlurSampler.RegisterSpace = 0;
            motionBlurSampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            motionBlurSampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            motionBlurSampler.MinLOD = 0.0f;
            motionBlurSampler.MaxLOD = D3D12_FLOAT32_MAX;

            D3D12_ROOT_SIGNATURE_DESC motionBlurRootSignatureDesc{};
            motionBlurRootSignatureDesc.NumParameters = static_cast<UINT>(std::size(motionBlurRootParameters));
            motionBlurRootSignatureDesc.pParameters = motionBlurRootParameters;
            motionBlurRootSignatureDesc.NumStaticSamplers = 1;
            motionBlurRootSignatureDesc.pStaticSamplers = &motionBlurSampler;
            motionBlurRootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

            ValidateShaderRootSignature(cameraVelocityShader, D3D12_SHADER_VISIBILITY_ALL, motionBlurRootSignatureDesc, "camera velocity root signature");

            ComPtr<ID3DBlob> motionBlurRootSignatureBlob;
            ComPtr<ID3DBlob> motionBlurRootSignatureError;
            ThrowIfFailed(
                D3D12SerializeRootSignature(&motionBlurRootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &motionBlurRootSignatureBlob, &motionBlurRootSignatureError),
                "Failed to serialize motion blur root signature.");
            ThrowIfFailed(
                device_->CreateRootSignature(0, motionBlurRootSignatureBlob->GetBufferPointer(), motionBlurRootSignatureBlob->GetBufferSize(), IID_PPV_ARGS(&sceneMotionBlurRootSignature_)),
                "Failed to create motion blur root signature.");

            D3D12_DESCRIPTOR_RANGE ssaoUav{};
            ssaoUav.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
            ssaoUav.NumDescriptors = 5;
            ssaoUav.BaseShaderRegister = 0;
            ssaoUav.OffsetInDescriptorsFromTableStart = 0;

            D3D12_DESCRIPTOR_RANGE ssaoSrv{};
            ssaoSrv.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            ssaoSrv.NumDescriptors = 5;
            ssaoSrv.BaseShaderRegister = 0;
            ssaoSrv.OffsetInDescriptorsFromTableStart = 0;

            D3D12_ROOT_PARAMETER ssaoRootParameters[4]{};
            ssaoRootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            ssaoRootParameters[0].Constants.ShaderRegister = 0;
            ssaoRootParameters[0].Constants.Num32BitValues = 4;
            ssaoRootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            ssaoRootParameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            ssaoRootParameters[1].Descriptor.ShaderRegister = 1;
            ssaoRootParameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            ssaoRootParameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            ssaoRootParameters[2].DescriptorTable.NumDescriptorRanges = 1;
            ssaoRootParameters[2].DescriptorTable.pDescriptorRanges = &ssaoUav;
            ssaoRootParameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            ssaoRootParameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            ssaoRootParameters[3].DescriptorTable.NumDescriptorRanges = 1;
            ssaoRootParameters[3].DescriptorTable.pDescriptorRanges = &ssaoSrv;
            ssaoRootParameters[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

            D3D12_STATIC_SAMPLER_DESC ssaoSamplers[2]{};
            ssaoSamplers[0].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            ssaoSamplers[0].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            ssaoSamplers[0].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            ssaoSamplers[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            ssaoSamplers[0].ShaderRegister = 0;
            ssaoSamplers[0].RegisterSpace = 0;
            ssaoSamplers[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            ssaoSamplers[0].ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            ssaoSamplers[0].MinLOD = 0.0f;
            ssaoSamplers[0].MaxLOD = D3D12_FLOAT32_MAX;
            ssaoSamplers[1] = ssaoSamplers[0];
            ssaoSamplers[1].AddressU = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            ssaoSamplers[1].AddressV = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            ssaoSamplers[1].AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            ssaoSamplers[1].BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
            ssaoSamplers[1].ShaderRegister = 1;

            D3D12_ROOT_SIGNATURE_DESC ssaoRootSignatureDesc{};
            ssaoRootSignatureDesc.NumParameters = static_cast<UINT>(std::size(ssaoRootParameters));
            ssaoRootSignatureDesc.pParameters = ssaoRootParameters;
            ssaoRootSignatureDesc.NumStaticSamplers = static_cast<UINT>(std::size(ssaoSamplers));
            ssaoRootSignatureDesc.pStaticSamplers = ssaoSamplers;
            ssaoRootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

            ValidateShaderRootSignature(linearizeDepthShader, D3D12_SHADER_VISIBILITY_ALL, ssaoRootSignatureDesc, "linearize depth root signature");

            ComPtr<ID3DBlob> ssaoRootSignatureBlob;
            ComPtr<ID3DBlob> ssaoRootSignatureError;
            ThrowIfFailed(
                D3D12SerializeRootSignature(&ssaoRootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &ssaoRootSignatureBlob, &ssaoRootSignatureError),
                "Failed to serialize ssao root signature.");
            ThrowIfFailed(
                device_->CreateRootSignature(0, ssaoRootSignatureBlob->GetBufferPointer(), ssaoRootSignatureBlob->GetBufferSize(), IID_PPV_ARGS(&sceneSsaoRootSignature_)),
                "Failed to create ssao root signature.");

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
                lightingPsoDesc.RTVFormats[0] = kSceneColorFormat;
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
                    psoDesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
                    psoDesc.InputLayout = { lineInputLayout, static_cast<UINT>(std::size(lineInputLayout)) };
                    psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
                    psoDesc.NumRenderTargets = 1;
                    psoDesc.RTVFormats[0] = kSceneColorFormat;
                    psoDesc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
                    psoDesc.SampleDesc.Count = 1;
                    ThrowIfFailed(device_->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&outPso)),
                        "Failed to create line pipeline state.");
                };

            createLinePso(true, sceneLinePso_);
            createLinePso(false, sceneOverlayLinePso_);

            {
                D3D12_COMPUTE_PIPELINE_STATE_DESC temporalPsoDesc{};
                temporalPsoDesc.pRootSignature = sceneTemporalRootSignature_.Get();
                temporalPsoDesc.CS = { temporalAAShader.bytecode->GetBufferPointer(), temporalAAShader.bytecode->GetBufferSize() };
                ThrowIfFailed(device_->CreateComputePipelineState(&temporalPsoDesc, IID_PPV_ARGS(&sceneTemporalPso_)),
                    "Failed to create temporal aa pipeline state.");

                temporalPsoDesc.CS = { temporalSharpenShader.bytecode->GetBufferPointer(), temporalSharpenShader.bytecode->GetBufferSize() };
                ThrowIfFailed(device_->CreateComputePipelineState(&temporalPsoDesc, IID_PPV_ARGS(&sceneTemporalSharpenPso_)),
                    "Failed to create temporal sharpen pipeline state.");

                temporalPsoDesc.CS = { temporalResolveShader.bytecode->GetBufferPointer(), temporalResolveShader.bytecode->GetBufferSize() };
                ThrowIfFailed(device_->CreateComputePipelineState(&temporalPsoDesc, IID_PPV_ARGS(&sceneTemporalResolvePso_)),
                    "Failed to create temporal resolve pipeline state.");
            }

            {
                D3D12_COMPUTE_PIPELINE_STATE_DESC cameraVelocityPsoDesc{};
                cameraVelocityPsoDesc.pRootSignature = sceneMotionBlurRootSignature_.Get();
                cameraVelocityPsoDesc.CS = { cameraVelocityShader.bytecode->GetBufferPointer(), cameraVelocityShader.bytecode->GetBufferSize() };
                ThrowIfFailed(device_->CreateComputePipelineState(&cameraVelocityPsoDesc, IID_PPV_ARGS(&sceneCameraVelocityPso_)),
                    "Failed to create camera velocity pipeline state.");

                D3D12_COMPUTE_PIPELINE_STATE_DESC linearizeDepthPsoDesc{};
                linearizeDepthPsoDesc.pRootSignature = sceneSsaoRootSignature_.Get();
                linearizeDepthPsoDesc.CS = { linearizeDepthShader.bytecode->GetBufferPointer(), linearizeDepthShader.bytecode->GetBufferSize() };
                ThrowIfFailed(device_->CreateComputePipelineState(&linearizeDepthPsoDesc, IID_PPV_ARGS(&sceneLinearizeDepthPso_)),
                    "Failed to create linearize depth pipeline state.");
            }

            ResizeSceneVertexBuffer(sceneLineVertexBuffer_, sceneLineMapped_, sceneLineVertexCapacity_, kSceneVertexCapacity);
            ResizeSceneVertexBuffer(sceneOverlayLineVertexBuffer_, sceneOverlayLineMapped_, sceneOverlayLineVertexCapacity_, kSceneVertexCapacity);
            sceneLineScratch_.reserve(4096);
            sceneOverlayLineScratch_.reserve(1536);
        }

