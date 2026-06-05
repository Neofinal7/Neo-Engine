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
                std::vector<D3D12_RESOURCE_BARRIER> barriers;
                std::vector<RenderGraphAccess> previousAccess(textures_.size(), RenderGraphAccess::ShaderRead);
                std::vector<bool> hasPreviousAccess(textures_.size(), false);

                for (PassRecord& pass : passes_)
                {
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
            RenderGraphTextureHandle smaaEdges{};
            RenderGraphTextureHandle smaaBlend{};
            RenderGraphTextureHandle smaaOutput{};
            RenderGraphTextureHandle taaHistoryA{};
            RenderGraphTextureHandle taaHistoryB{};
            RenderGraphTextureHandle taaMetadataA{};
            RenderGraphTextureHandle taaMetadataB{};
            RenderGraphTextureHandle taaDepthA{};
            RenderGraphTextureHandle taaDepthB{};
        };

        SceneGraphResources ImportSceneGraphResources(FrameRenderGraph& graph)
        {
            auto importTexture = [&](std::string_view name, ID3D12Resource* resource, D3D12_RESOURCE_STATES& state, D3D12_GPU_DESCRIPTOR_HANDLE srvGpu, D3D12_CPU_DESCRIPTOR_HANDLE rtv = {}, D3D12_CPU_DESCRIPTOR_HANDLE dsv = {})
            {
                RenderGraphTextureViews views{};
                views.srvGpu = srvGpu;
                views.rtv = rtv;
                views.dsv = dsv;
                return graph.ImportTexture(name, resource, state, views);
            };

            SceneGraphResources resources{};
            resources.sceneColor = importTexture("SceneColor", sceneColorTexture_.Get(), sceneColorState_, sceneColorSceneSrvGpu_, sceneColorRtv_);
            resources.scenePresentation = importTexture("ScenePresentation", scenePresentationTexture_.Get(), scenePresentationState_, scenePresentationSrvGpu_, scenePresentationRtv_);
            resources.sceneDepth = importTexture("SceneDepth", sceneDepthTexture_.Get(), sceneDepthState_, sceneDepthSrvGpu_, {}, sceneDsvHandle_);
            resources.gbufferAlbedo = importTexture("GBufferAlbedo", sceneGBufferAlbedoTexture_.Get(), sceneGBufferAlbedoState_, sceneGBufferAlbedoSrvGpu_, sceneGBufferAlbedoRtv_);
            resources.gbufferNormal = importTexture("GBufferNormal", sceneGBufferNormalTexture_.Get(), sceneGBufferNormalState_, sceneGBufferNormalSrvGpu_, sceneGBufferNormalRtv_);
            resources.gbufferMaterial = importTexture("GBufferMaterial", sceneGBufferMaterialTexture_.Get(), sceneGBufferMaterialState_, sceneGBufferMaterialSrvGpu_, sceneGBufferMaterialRtv_);
            resources.motion = importTexture("Motion", sceneMotionTexture_.Get(), sceneMotionState_, sceneMotionSrvGpu_, sceneMotionRtv_);
            resources.smaaEdges = importTexture("SmaaEdges", sceneSmaaEdgesTexture_.Get(), sceneSmaaEdgesState_, sceneSmaaEdgesSrvGpu_, sceneSmaaEdgesRtv_);
            resources.smaaBlend = importTexture("SmaaBlend", sceneSmaaBlendTexture_.Get(), sceneSmaaBlendState_, sceneSmaaBlendSrvGpu_, sceneSmaaBlendRtv_);
            resources.smaaOutput = importTexture("SmaaOutput", sceneSmaaOutputTexture_.Get(), sceneSmaaOutputState_, sceneSmaaOutputSrvGpu_, sceneSmaaOutputRtv_);
            resources.taaHistoryA = importTexture("TaaHistoryA", sceneTaaHistoryTextureA_.Get(), sceneTaaHistoryStateA_, sceneTaaHistorySrvGpuA_, sceneTaaHistoryRtvA_);
            resources.taaHistoryB = importTexture("TaaHistoryB", sceneTaaHistoryTextureB_.Get(), sceneTaaHistoryStateB_, sceneTaaHistorySrvGpuB_, sceneTaaHistoryRtvB_);
            resources.taaMetadataA = importTexture("TaaMetadataA", sceneTaaMetadataTextureA_.Get(), sceneTaaMetadataStateA_, sceneTaaMetadataSrvGpuA_, sceneTaaMetadataRtvA_);
            resources.taaMetadataB = importTexture("TaaMetadataB", sceneTaaMetadataTextureB_.Get(), sceneTaaMetadataStateB_, sceneTaaMetadataSrvGpuB_, sceneTaaMetadataRtvB_);
            resources.taaDepthA = importTexture("TaaDepthA", sceneTaaDepthTextureA_.Get(), sceneTaaDepthStateA_, sceneTaaDepthSrvGpuA_, sceneTaaDepthRtvA_);
            resources.taaDepthB = importTexture("TaaDepthB", sceneTaaDepthTextureB_.Get(), sceneTaaDepthStateB_, sceneTaaDepthSrvGpuB_, sceneTaaDepthRtvB_);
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
            }
            renderGraphTransientTextures_.clear();
        }

        RenderGraphTextureCacheEntry& AcquireRenderGraphTransientTexture(std::string_view name, const RenderGraphTextureDesc& desc)
        {
            const std::string key(name);
            RenderGraphTextureCacheEntry& entry = renderGraphTransientTextures_[key];
            const bool needsSrv = true;
            const bool needsUav = (desc.flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) != 0;
            const bool recreateResource = entry.resource == nullptr
                || entry.desc.width != desc.width
                || entry.desc.height != desc.height
                || entry.desc.format != desc.format
                || entry.desc.flags != desc.flags
                || entry.desc.hasClearValue != desc.hasClearValue;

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

            if (recreateResource)
            {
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
                ThrowIfFailed(
                    device_->CreateCommittedResource(
                        &heapProps,
                        D3D12_HEAP_FLAG_NONE,
                        &resourceDesc,
                        desc.initialState,
                        clearValue,
                        IID_PPV_ARGS(&entry.resource)),
                    "Failed to create transient render-graph texture.");

                D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
                srvDesc.Format = desc.format;
                srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                srvDesc.Texture2D.MipLevels = 1;
                device_->CreateShaderResourceView(entry.resource.Get(), &srvDesc, entry.views.srvCpu);

                if (needsUav)
                {
                    D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
                    uavDesc.Format = desc.format;
                    uavDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                    device_->CreateUnorderedAccessView(entry.resource.Get(), nullptr, &uavDesc, entry.views.uavCpu);
                }

                entry.desc = desc;
                entry.currentState = desc.initialState;
            }

            return entry;
        }
