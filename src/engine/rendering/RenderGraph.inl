// Frame render graph, transient texture cache, automatic state transitions, and compute/UAV helpers.
// This file is included by EngineAppRendererPart1.inl and lives inside Dx12Renderer.

        enum class RenderGraphPassType
        {
            Graphics,
            Compute
        };

        enum class RenderGraphAccess
        {
            ShaderRead,
            RenderTarget,
            DepthWrite,
            DepthRead,
            UnorderedAccess,
            CopySource,
            CopyDest
        };

        struct RenderGraphTextureDesc
        {
            UINT width = 0;
            UINT height = 0;
            DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
            D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE;
            D3D12_RESOURCE_STATES initialState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            D3D12_CLEAR_VALUE clearValue{};
            bool hasClearValue = false;
        };

        struct RenderGraphTextureViews
        {
            D3D12_CPU_DESCRIPTOR_HANDLE srvCpu{};
            D3D12_GPU_DESCRIPTOR_HANDLE srvGpu{};
            D3D12_CPU_DESCRIPTOR_HANDLE uavCpu{};
            D3D12_GPU_DESCRIPTOR_HANDLE uavGpu{};
            D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
            D3D12_CPU_DESCRIPTOR_HANDLE dsv{};
            DXGI_FORMAT srvFormat = DXGI_FORMAT_UNKNOWN;
            DXGI_FORMAT rtvFormat = DXGI_FORMAT_UNKNOWN;
            DXGI_FORMAT dsvFormat = DXGI_FORMAT_UNKNOWN;
        };

        struct RenderGraphTextureHandle
        {
            UINT index = std::numeric_limits<UINT>::max();

            bool IsValid() const noexcept
            {
                return index != std::numeric_limits<UINT>::max();
            }
        };

        struct RenderGraphTextureCacheEntry
        {
            RenderGraphTextureDesc desc{};
            ComPtr<ID3D12Resource> resource{};
            RenderGraphTextureViews views{};
            D3D12_RESOURCE_STATES currentState = D3D12_RESOURCE_STATE_COMMON;
            bool srvAllocated = false;
            bool uavAllocated = false;
            bool rtvAllocated = false;
        };

        class FrameRenderGraph
        {
        public:
            struct TextureRecord
            {
                std::string name{};
                ID3D12Resource* resource = nullptr;
                RenderGraphTextureViews views{};
                D3D12_RESOURCE_STATES currentState = D3D12_RESOURCE_STATE_COMMON;
                D3D12_RESOURCE_STATES finalState = D3D12_RESOURCE_STATE_COMMON;
                D3D12_RESOURCE_STATES* externalState = nullptr;
                RenderGraphTextureCacheEntry* cacheEntry = nullptr;
                bool hasFinalState = false;
            };

            struct TextureUse
            {
                UINT textureIndex = 0;
                RenderGraphAccess access = RenderGraphAccess::ShaderRead;
            };

            struct PassRecord
            {
                std::string name{};
                RenderGraphPassType type = RenderGraphPassType::Graphics;
                std::vector<TextureUse> uses{};
                std::function<void(FrameRenderGraph&)> execute{};
            };

            explicit FrameRenderGraph(Dx12Renderer& renderer)
                : renderer_(renderer)
            {
            }

            RenderGraphTextureHandle ImportTexture(
                std::string_view name,
                ID3D12Resource* resource,
                D3D12_RESOURCE_STATES& externalState,
                const RenderGraphTextureViews& views)
            {
                TextureRecord record{};
                record.name = std::string(name);
                record.resource = resource;
                record.views = views;
                record.currentState = externalState;
                record.externalState = &externalState;
                textures_.push_back(record);
                return RenderGraphTextureHandle{ static_cast<UINT>(textures_.size() - 1) };
            }

            RenderGraphTextureHandle CreateTransientTexture(std::string_view name, const RenderGraphTextureDesc& desc)
            {
                RenderGraphTextureCacheEntry& cacheEntry = renderer_.AcquireRenderGraphTransientTexture(name, desc);
                TextureRecord record{};
                record.name = std::string(name);
                record.resource = cacheEntry.resource.Get();
                record.views = cacheEntry.views;
                record.currentState = cacheEntry.currentState;
                record.cacheEntry = &cacheEntry;
                textures_.push_back(record);
                return RenderGraphTextureHandle{ static_cast<UINT>(textures_.size() - 1) };
            }

            UINT AddPass(std::string_view name, RenderGraphPassType type, std::function<void(FrameRenderGraph&)> execute)
            {
                PassRecord pass{};
                pass.name = std::string(name);
                pass.type = type;
                pass.execute = std::move(execute);
                passes_.push_back(std::move(pass));
                return static_cast<UINT>(passes_.size() - 1);
            }

            void ReadTexture(UINT passIndex, RenderGraphTextureHandle texture)
            {
                RegisterUse(passIndex, texture, RenderGraphAccess::ShaderRead);
            }

            void WriteRenderTarget(UINT passIndex, RenderGraphTextureHandle texture)
            {
                RegisterUse(passIndex, texture, RenderGraphAccess::RenderTarget);
            }

            void WriteDepth(UINT passIndex, RenderGraphTextureHandle texture)
            {
                RegisterUse(passIndex, texture, RenderGraphAccess::DepthWrite);
            }

            void ReadDepth(UINT passIndex, RenderGraphTextureHandle texture)
            {
                RegisterUse(passIndex, texture, RenderGraphAccess::DepthRead);
            }

            void WriteUav(UINT passIndex, RenderGraphTextureHandle texture)
            {
                RegisterUse(passIndex, texture, RenderGraphAccess::UnorderedAccess);
            }

            void ReadCopySource(UINT passIndex, RenderGraphTextureHandle texture)
            {
                RegisterUse(passIndex, texture, RenderGraphAccess::CopySource);
            }

            void WriteCopyDest(UINT passIndex, RenderGraphTextureHandle texture)
            {
                RegisterUse(passIndex, texture, RenderGraphAccess::CopyDest);
            }

            void SetFinalState(RenderGraphTextureHandle texture, D3D12_RESOURCE_STATES state)
            {
                if (!texture.IsValid())
                {
                    throw std::runtime_error("Render graph texture handle is invalid.");
                }

                TextureRecord& record = textures_.at(texture.index);
                record.finalState = state;
                record.hasFinalState = true;
            }

            ID3D12Resource* Resource(RenderGraphTextureHandle handle) const
            {
                return textures_.at(handle.index).resource;
            }

            D3D12_GPU_DESCRIPTOR_HANDLE Srv(RenderGraphTextureHandle handle) const
            {
                return textures_.at(handle.index).views.srvGpu;
            }

            D3D12_GPU_DESCRIPTOR_HANDLE Uav(RenderGraphTextureHandle handle) const
            {
                return textures_.at(handle.index).views.uavGpu;
            }

            D3D12_CPU_DESCRIPTOR_HANDLE Rtv(RenderGraphTextureHandle handle) const
            {
                return textures_.at(handle.index).views.rtv;
            }

            D3D12_CPU_DESCRIPTOR_HANDLE Dsv(RenderGraphTextureHandle handle) const
            {
                return textures_.at(handle.index).views.dsv;
            }

            void Execute()
            {
                const std::vector<UINT> executionOrder = BuildExecutionOrder();
                std::vector<D3D12_RESOURCE_BARRIER> barriers;
                std::vector<RenderGraphAccess> previousAccess(textures_.size(), RenderGraphAccess::ShaderRead);
                std::vector<bool> hasPreviousAccess(textures_.size(), false);

                for (UINT passIndex : executionOrder)
                {
                    PassRecord& pass = passes_[passIndex];
                    barriers.clear();

                    for (const TextureUse& use : pass.uses)
                    {
                        TextureRecord& texture = textures_[use.textureIndex];
                        if (texture.resource == nullptr)
                        {
                            continue;
                        }

                        const D3D12_RESOURCE_STATES desiredState = AccessToState(use.access, pass.type);
                        if (texture.currentState != desiredState)
                        {
                            barriers.push_back(TransitionBarrier(texture.resource, texture.currentState, desiredState));
                            texture.currentState = desiredState;
                        }
                        else if (desiredState == D3D12_RESOURCE_STATE_UNORDERED_ACCESS
                            && hasPreviousAccess[use.textureIndex]
                            && previousAccess[use.textureIndex] == RenderGraphAccess::UnorderedAccess)
                        {
                            barriers.push_back(UavBarrier(texture.resource));
                        }

                        previousAccess[use.textureIndex] = use.access;
                        hasPreviousAccess[use.textureIndex] = true;
                    }

                    if (!barriers.empty())
                    {
                        GpuTimingScope barrierScope(renderer_, "Render Graph Barriers");
                        renderer_.commandList_->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
                    }

                    if (pass.execute)
                    {
                        pass.execute(*this);
                    }
                }

                barriers.clear();
                for (TextureRecord& texture : textures_)
                {
                    if (!texture.hasFinalState || texture.resource == nullptr || texture.currentState == texture.finalState)
                    {
                        continue;
                    }

                    barriers.push_back(TransitionBarrier(texture.resource, texture.currentState, texture.finalState));
                    texture.currentState = texture.finalState;
                }

                if (!barriers.empty())
                {
                    GpuTimingScope barrierScope(renderer_, "Render Graph Barriers");
                    renderer_.commandList_->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
                }

                for (TextureRecord& texture : textures_)
                {
                    if (texture.externalState != nullptr)
                    {
                        *texture.externalState = texture.currentState;
                    }
                    else if (texture.cacheEntry != nullptr)
                    {
                        texture.cacheEntry->currentState = texture.currentState;
                    }
                }
            }

            private:
            void RegisterUse(UINT passIndex, RenderGraphTextureHandle texture, RenderGraphAccess access)
            {
                if (!texture.IsValid())
                {
                    throw std::runtime_error("Render graph texture handle is invalid.");
                }
                if (passIndex >= passes_.size())
                {
                    throw std::runtime_error("Render graph pass index is invalid.");
                }
                if (texture.index >= textures_.size())
                {
                    throw std::runtime_error("Render graph texture handle is out of range.");
                }

                passes_[passIndex].uses.push_back(TextureUse{ texture.index, access });
            }

            static D3D12_RESOURCE_STATES AccessToState(RenderGraphAccess access, RenderGraphPassType passType)
            {
                switch (access)
                {
                case RenderGraphAccess::ShaderRead:
                case RenderGraphAccess::DepthRead:
                    return passType == RenderGraphPassType::Compute
                        ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
                        : D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                case RenderGraphAccess::RenderTarget:
                    return D3D12_RESOURCE_STATE_RENDER_TARGET;
                case RenderGraphAccess::DepthWrite:
                    return D3D12_RESOURCE_STATE_DEPTH_WRITE;
                case RenderGraphAccess::UnorderedAccess:
                    return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
                case RenderGraphAccess::CopySource:
                    return D3D12_RESOURCE_STATE_COPY_SOURCE;
                case RenderGraphAccess::CopyDest:
                    return D3D12_RESOURCE_STATE_COPY_DEST;
                default:
                    return D3D12_RESOURCE_STATE_COMMON;
                }
            }

            std::vector<UINT> BuildExecutionOrder() const
            {
                std::vector<std::vector<UINT>> edges(passes_.size());
                std::vector<UINT> indegree(passes_.size(), 0);
                std::vector<std::vector<UINT>> lastUsers(textures_.size());
                std::vector<UINT> lastWriter(textures_.size(), std::numeric_limits<UINT>::max());

                auto addDependency = [&](UINT before, UINT after)
                {
                    if (before == after || before == std::numeric_limits<UINT>::max())
                    {
                        return;
                    }

                    std::vector<UINT>& passEdges = edges[before];
                    if (std::find(passEdges.begin(), passEdges.end(), after) == passEdges.end())
                    {
                        passEdges.push_back(after);
                        ++indegree[after];
                    }
                };

                auto isWriteAccess = [](RenderGraphAccess access)
                {
                    return access == RenderGraphAccess::RenderTarget
                        || access == RenderGraphAccess::DepthWrite
                        || access == RenderGraphAccess::UnorderedAccess
                        || access == RenderGraphAccess::CopyDest;
                };

                for (UINT passIndex = 0; passIndex < static_cast<UINT>(passes_.size()); ++passIndex)
                {
                    for (const TextureUse& use : passes_[passIndex].uses)
                    {
                        if (use.textureIndex >= textures_.size())
                        {
                            continue;
                        }

                        if (isWriteAccess(use.access))
                        {
                            for (UINT userPass : lastUsers[use.textureIndex])
                            {
                                addDependency(userPass, passIndex);
                            }
                            lastWriter[use.textureIndex] = passIndex;
                        }
                        else
                        {
                            addDependency(lastWriter[use.textureIndex], passIndex);
                        }

                        lastUsers[use.textureIndex].push_back(passIndex);
                    }
                }

                std::vector<UINT> order;
                order.reserve(passes_.size());
                std::vector<bool> queued(passes_.size(), false);

                for (UINT scan = 0; scan < static_cast<UINT>(passes_.size()); ++scan)
                {
                    for (UINT passIndex = 0; passIndex < static_cast<UINT>(passes_.size()); ++passIndex)
                    {
                        if (!queued[passIndex] && indegree[passIndex] == 0)
                        {
                            queued[passIndex] = true;
                            order.push_back(passIndex);
                            for (UINT dependent : edges[passIndex])
                            {
                                --indegree[dependent];
                            }
                        }
                    }
                }

                if (order.size() != passes_.size())
                {
                    throw std::runtime_error("Render graph contains a cyclic pass dependency.");
                }

                return order;
            }

            Dx12Renderer& renderer_;
            std::vector<TextureRecord> textures_{};
            std::vector<PassRecord> passes_{};
        };

        struct SceneGraphResources
        {
            RenderGraphTextureHandle sceneColor{};
            RenderGraphTextureHandle scenePresentation{};
            RenderGraphTextureHandle sceneDepth{};
            RenderGraphTextureHandle gbufferAlbedo{};
            RenderGraphTextureHandle gbufferNormal{};
            RenderGraphTextureHandle gbufferMaterial{};
            RenderGraphTextureHandle motion{};
            RenderGraphTextureHandle taaHistoryA{};
            RenderGraphTextureHandle taaHistoryB{};
            RenderGraphTextureHandle taaMetadataA{};
            RenderGraphTextureHandle taaMetadataB{};
            RenderGraphTextureHandle taaDepthA{};
            RenderGraphTextureHandle taaDepthB{};
        };

        SceneGraphResources ImportSceneGraphResources(FrameRenderGraph& graph)
        {
            auto importTexture = [&](std::string_view name,
                ID3D12Resource* resource,
                D3D12_RESOURCE_STATES& state,
                D3D12_GPU_DESCRIPTOR_HANDLE srvGpu,
                D3D12_CPU_DESCRIPTOR_HANDLE rtv = {},
                D3D12_CPU_DESCRIPTOR_HANDLE dsv = {},
                DXGI_FORMAT srvFormat = DXGI_FORMAT_UNKNOWN,
                DXGI_FORMAT rtvFormat = DXGI_FORMAT_UNKNOWN,
                DXGI_FORMAT dsvFormat = DXGI_FORMAT_UNKNOWN)
            {
                RenderGraphTextureViews views{};
                views.srvGpu = srvGpu;
                views.rtv = rtv;
                views.dsv = dsv;
                views.srvFormat = srvFormat;
                views.rtvFormat = rtvFormat;
                views.dsvFormat = dsvFormat;
                return graph.ImportTexture(name, resource, state, views);
            };

            SceneGraphResources resources{};
            resources.sceneColor = importTexture("SceneColor", sceneColorTexture_.Get(), sceneColorState_, sceneColorSceneSrvGpu_, sceneColorRtv_, {}, kSceneColorFormat, kSceneColorFormat);
            resources.scenePresentation = importTexture("ScenePresentation", scenePresentationTexture_.Get(), scenePresentationState_, scenePresentationSrvGpu_, scenePresentationRtv_, {}, kScenePresentationFormat, kScenePresentationFormat);
            resources.sceneDepth = importTexture("SceneDepth", sceneDepthTexture_.Get(), sceneDepthState_, sceneDepthSrvGpu_, {}, sceneDsvHandle_, kSceneDepthSrvFormat, DXGI_FORMAT_UNKNOWN, kSceneDepthStencilFormat);
            resources.gbufferAlbedo = importTexture("GBufferAlbedo", sceneGBufferAlbedoTexture_.Get(), sceneGBufferAlbedoState_, sceneGBufferAlbedoSrvGpu_, sceneGBufferAlbedoRtv_, {}, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM);
            resources.gbufferNormal = importTexture("GBufferNormal", sceneGBufferNormalTexture_.Get(), sceneGBufferNormalState_, sceneGBufferNormalSrvGpu_, sceneGBufferNormalRtv_, {}, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM);
            resources.gbufferMaterial = importTexture("GBufferMaterial", sceneGBufferMaterialTexture_.Get(), sceneGBufferMaterialState_, sceneGBufferMaterialSrvGpu_, sceneGBufferMaterialRtv_, {}, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM);
            resources.motion = importTexture("Motion", sceneMotionTexture_.Get(), sceneMotionState_, sceneMotionSrvGpu_, sceneMotionRtv_, {}, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT);
            resources.taaHistoryA = importTexture("TaaHistoryA", sceneTaaHistoryTextureA_.Get(), sceneTaaHistoryStateA_, sceneTaaHistorySrvGpuA_, sceneTaaHistoryRtvA_, {}, kSceneColorFormat, kSceneColorFormat);
            resources.taaHistoryB = importTexture("TaaHistoryB", sceneTaaHistoryTextureB_.Get(), sceneTaaHistoryStateB_, sceneTaaHistorySrvGpuB_, sceneTaaHistoryRtvB_, {}, kSceneColorFormat, kSceneColorFormat);
            resources.taaMetadataA = importTexture("TaaMetadataA", sceneTaaMetadataTextureA_.Get(), sceneTaaMetadataStateA_, sceneTaaMetadataSrvGpuA_, sceneTaaMetadataRtvA_, {}, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT);
            resources.taaMetadataB = importTexture("TaaMetadataB", sceneTaaMetadataTextureB_.Get(), sceneTaaMetadataStateB_, sceneTaaMetadataSrvGpuB_, sceneTaaMetadataRtvB_, {}, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT);
            resources.taaDepthA = importTexture("TaaDepthA", sceneTaaDepthTextureA_.Get(), sceneTaaDepthStateA_, sceneTaaDepthSrvGpuA_, sceneTaaDepthRtvA_, {}, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32_FLOAT);
            resources.taaDepthB = importTexture("TaaDepthB", sceneTaaDepthTextureB_.Get(), sceneTaaDepthStateB_, sceneTaaDepthSrvGpuB_, sceneTaaDepthRtvB_, {}, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32_FLOAT);
            return resources;
        }

        void ReleaseRenderGraphTransientTextures()
        {
            for (auto& [ignoredName, entry] : renderGraphTransientTextures_)
            {
                if (entry.srvAllocated)
                {
                    sceneDescriptorAllocator_.Free(entry.views.srvCpu);
                }
                if (entry.uavAllocated)
                {
                    sceneDescriptorAllocator_.Free(entry.views.uavCpu);
                }
                if (entry.rtvAllocated)
                {
                    sceneRtvDescriptorAllocator_.Free(entry.views.rtv);
                }
            }
            renderGraphTransientTextures_.clear();
        }

        RenderGraphTextureCacheEntry& AcquireRenderGraphTransientTexture(std::string_view name, const RenderGraphTextureDesc& desc)
        {
            const std::string key(name);
            RenderGraphTextureCacheEntry& entry = renderGraphTransientTextures_[key];
            const bool needsSrv = true;
            const bool needsUav = (desc.flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) != 0;
            const bool needsRtv = (desc.flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) != 0;
            const bool clearValueChanged = desc.hasClearValue
                && std::memcmp(&entry.desc.clearValue, &desc.clearValue, sizeof(D3D12_CLEAR_VALUE)) != 0;
            const bool recreateResource = entry.resource == nullptr
                || entry.desc.width != desc.width
                || entry.desc.height != desc.height
                || entry.desc.format != desc.format
                || entry.desc.flags != desc.flags
                || entry.desc.initialState != desc.initialState
                || entry.desc.hasClearValue != desc.hasClearValue
                || clearValueChanged;

            const bool descriptorsChange = (!needsUav && entry.uavAllocated) || (!needsRtv && entry.rtvAllocated);
            const bool needsGpuWait = entry.resource != nullptr
                && commandQueue_ != nullptr
                && fence_ != nullptr
                && fenceEvent_ != nullptr
                && (recreateResource || descriptorsChange);
            if (needsGpuWait)
            {
                // Descriptor slots and the resource are reused below. Older
                // command lists must finish reading them before either is
                // released or rewritten.
                WaitForGpu();
            }

            if (!needsUav && entry.uavAllocated)
            {
                sceneDescriptorAllocator_.Free(entry.views.uavCpu);
                entry.views.uavCpu = {};
                entry.views.uavGpu = {};
                entry.uavAllocated = false;
            }
            if (!needsRtv && entry.rtvAllocated)
            {
                sceneRtvDescriptorAllocator_.Free(entry.views.rtv);
                entry.views.rtv = {};
                entry.rtvAllocated = false;
            }

            if (needsSrv && !entry.srvAllocated)
            {
                sceneDescriptorAllocator_.Allocate(&entry.views.srvCpu, &entry.views.srvGpu);
                entry.srvAllocated = true;
            }

            if (needsUav && !entry.uavAllocated)
            {
                sceneDescriptorAllocator_.Allocate(&entry.views.uavCpu, &entry.views.uavGpu);
                entry.uavAllocated = true;
            }

            if (needsRtv && !entry.rtvAllocated)
            {
                sceneRtvDescriptorAllocator_.AllocateCpu(&entry.views.rtv);
                entry.rtvAllocated = true;
            }

            if (recreateResource)
            {
                // The cache reuses descriptor slots. Both the old resource and
                // its SRV/UAV must remain untouched until older command lists
                // finish executing.
                D3D12_HEAP_PROPERTIES heapProps{};
                heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

                D3D12_RESOURCE_DESC resourceDesc{};
                resourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                resourceDesc.Width = std::max<UINT>(desc.width, 1u);
                resourceDesc.Height = std::max<UINT>(desc.height, 1u);
                resourceDesc.DepthOrArraySize = 1;
                resourceDesc.MipLevels = 1;
                resourceDesc.Format = desc.format;
                resourceDesc.SampleDesc.Count = 1;
                resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
                resourceDesc.Flags = desc.flags;

                const D3D12_CLEAR_VALUE* clearValue = desc.hasClearValue ? &desc.clearValue : nullptr;
                ComPtr<ID3D12Resource> newResource;
                ThrowIfFailed(
                    device_->CreateCommittedResource(
                        &heapProps,
                        D3D12_HEAP_FLAG_NONE,
                        &resourceDesc,
                        desc.initialState,
                        clearValue,
                        IID_PPV_ARGS(&newResource)),
                    "Failed to create transient render-graph texture.");

                D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
                srvDesc.Format = desc.format;
                srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                srvDesc.Texture2D.MipLevels = 1;
                device_->CreateShaderResourceView(newResource.Get(), &srvDesc, entry.views.srvCpu);

                if (needsUav)
                {
                    D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
                    uavDesc.Format = desc.format;
                    uavDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                    device_->CreateUnorderedAccessView(newResource.Get(), nullptr, &uavDesc, entry.views.uavCpu);
                }

                if (needsRtv)
                {
                    device_->CreateRenderTargetView(newResource.Get(), nullptr, entry.views.rtv);
                }

                if (entry.resource != nullptr)
                {
                    frameUploadGarbage_[frameIndex_].push_back(entry.resource);
                }
                entry.resource = std::move(newResource);
                entry.desc = desc;
                entry.currentState = desc.initialState;
            }

            return entry;
        }
