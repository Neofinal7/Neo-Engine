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
                std::vector<UINT> explicitDependencies{};
                std::function<void(FrameRenderGraph&)> execute{};
            };

            explicit FrameRenderGraph(Dx12Renderer& renderer)
                : renderer_(renderer)
            {
            }

            void Reset()
            {
                for (TextureRecord& texture : textures_)
                {
                    texture.name.clear();
                    texture.resource = nullptr;
                    texture.views = {};
                    texture.currentState = D3D12_RESOURCE_STATE_COMMON;
                    texture.finalState = D3D12_RESOURCE_STATE_COMMON;
                    texture.externalState = nullptr;
                    texture.cacheEntry = nullptr;
                    texture.hasFinalState = false;
                }
                for (PassRecord& pass : passes_)
                {
                    pass.name.clear();
                    pass.type = RenderGraphPassType::Graphics;
                    pass.uses.clear();
                    pass.explicitDependencies.clear();
                    pass.execute = {};
                }
                textureCount_ = 0;
                passCount_ = 0;
                executionOrder_.clear();
                barriers_.clear();
            }

            RenderGraphTextureHandle ImportTexture(
                std::string_view name,
                ID3D12Resource* resource,
                D3D12_RESOURCE_STATES& externalState,
                const RenderGraphTextureViews& views)
            {
                TextureRecord& record = AcquireTextureRecord();
                record.name.assign(name.data(), name.size());
                record.resource = resource;
                record.views = views;
                record.currentState = externalState;
                record.finalState = D3D12_RESOURCE_STATE_COMMON;
                record.externalState = &externalState;
                record.cacheEntry = nullptr;
                record.hasFinalState = false;
                return RenderGraphTextureHandle{ static_cast<UINT>(textureCount_ - 1) };
            }

            RenderGraphTextureHandle CreateTransientTexture(std::string_view name, const RenderGraphTextureDesc& desc)
            {
                RenderGraphTextureCacheEntry& cacheEntry = renderer_.AcquireRenderGraphTransientTexture(name, desc);
                TextureRecord& record = AcquireTextureRecord();
                record.name.assign(name.data(), name.size());
                record.resource = cacheEntry.resource.Get();
                record.views = cacheEntry.views;
                record.currentState = cacheEntry.currentState;
                record.finalState = D3D12_RESOURCE_STATE_COMMON;
                record.externalState = nullptr;
                record.cacheEntry = &cacheEntry;
                record.hasFinalState = false;
                return RenderGraphTextureHandle{ static_cast<UINT>(textureCount_ - 1) };
            }

            UINT AddPass(std::string_view name, RenderGraphPassType type, std::function<void(FrameRenderGraph&)> execute)
            {
                if (passCount_ == passes_.size())
                {
                    passes_.emplace_back();
                }

                PassRecord& pass = passes_[passCount_++];
                pass.name = std::string(name);
                pass.type = type;
                pass.uses.clear();
                pass.explicitDependencies.clear();
                pass.execute = std::move(execute);
                return static_cast<UINT>(passCount_ - 1);
            }

            void AddDependency(UINT beforePass, UINT afterPass)
            {
                if (beforePass >= passCount_ || afterPass >= passCount_)
                {
                    NEO_LOG_ERRORF(
                        "RenderGraph",
                        "Explicit dependency referenced invalid pass. Before=%u After=%u Passes=%zu.",
                        beforePass,
                        afterPass,
                        passCount_);
                    throw std::runtime_error("Render graph pass dependency is invalid.");
                }

                std::vector<UINT>& dependencies = passes_[afterPass].explicitDependencies;
                if (std::find(dependencies.begin(), dependencies.end(), beforePass) == dependencies.end())
                {
                    dependencies.push_back(beforePass);
                }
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
                    NEO_LOG_ERROR("RenderGraph", "SetFinalState received an invalid texture handle.");
                    throw std::runtime_error("Render graph texture handle is invalid.");
                }

                TextureRecord& record = TextureAt(texture);
                record.finalState = state;
                record.hasFinalState = true;
            }

            ID3D12Resource* Resource(RenderGraphTextureHandle handle) const
            {
                return TextureAt(handle).resource;
            }

            D3D12_GPU_DESCRIPTOR_HANDLE Srv(RenderGraphTextureHandle handle) const
            {
                return TextureAt(handle).views.srvGpu;
            }

            D3D12_GPU_DESCRIPTOR_HANDLE Uav(RenderGraphTextureHandle handle) const
            {
                return TextureAt(handle).views.uavGpu;
            }

            D3D12_CPU_DESCRIPTOR_HANDLE Rtv(RenderGraphTextureHandle handle) const
            {
                return TextureAt(handle).views.rtv;
            }

            D3D12_CPU_DESCRIPTOR_HANDLE Dsv(RenderGraphTextureHandle handle) const
            {
                return TextureAt(handle).views.dsv;
            }

            void Execute()
            {
                const std::vector<UINT>& executionOrder = BuildExecutionOrder();
                NEO_LOG_TRACEF("RenderGraph", "Executing render graph. Textures=%zu Passes=%zu.", textureCount_, passCount_);
                barriers_.clear();
                if (previousAccess_.size() < textureCount_)
                {
                    previousAccess_.resize(textureCount_);
                }
                std::fill(previousAccess_.begin(), previousAccess_.begin() + textureCount_, RenderGraphAccess::ShaderRead);
                if (hasPreviousAccess_.size() < textureCount_)
                {
                    hasPreviousAccess_.resize(textureCount_);
                }
                std::fill(hasPreviousAccess_.begin(), hasPreviousAccess_.begin() + textureCount_, false);

                for (UINT passIndex : executionOrder)
                {
                    PassRecord& pass = passes_[passIndex];
                    barriers_.clear();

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
                            barriers_.push_back(TransitionBarrier(texture.resource, texture.currentState, desiredState));
                            texture.currentState = desiredState;
                        }
                        else if (desiredState == D3D12_RESOURCE_STATE_UNORDERED_ACCESS
                            && hasPreviousAccess_[use.textureIndex]
                            && previousAccess_[use.textureIndex] == RenderGraphAccess::UnorderedAccess)
                        {
                            barriers_.push_back(UavBarrier(texture.resource));
                        }

                        previousAccess_[use.textureIndex] = use.access;
                        hasPreviousAccess_[use.textureIndex] = true;
                    }

                    if (!barriers_.empty())
                    {
                        GpuTimingScope barrierScope(renderer_, "Render Graph Barriers");
                        renderer_.commandList_->ResourceBarrier(static_cast<UINT>(barriers_.size()), barriers_.data());
                    }

                    if (pass.execute)
                    {
                        pass.execute(*this);
                    }
                }

                barriers_.clear();
                for (std::size_t textureIndex = 0; textureIndex < textureCount_; ++textureIndex)
                {
                    TextureRecord& texture = textures_[textureIndex];
                    if (!texture.hasFinalState || texture.resource == nullptr || texture.currentState == texture.finalState)
                    {
                        continue;
                    }

                    barriers_.push_back(TransitionBarrier(texture.resource, texture.currentState, texture.finalState));
                    texture.currentState = texture.finalState;
                }

                if (!barriers_.empty())
                {
                    GpuTimingScope barrierScope(renderer_, "Render Graph Barriers");
                    renderer_.commandList_->ResourceBarrier(static_cast<UINT>(barriers_.size()), barriers_.data());
                }

                for (std::size_t textureIndex = 0; textureIndex < textureCount_; ++textureIndex)
                {
                    TextureRecord& texture = textures_[textureIndex];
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
            TextureRecord& AcquireTextureRecord()
            {
                if (textureCount_ == textures_.size())
                {
                    textures_.emplace_back();
                }

                TextureRecord& record = textures_[textureCount_++];
                record.name.clear();
                record.resource = nullptr;
                record.views = {};
                record.currentState = D3D12_RESOURCE_STATE_COMMON;
                record.finalState = D3D12_RESOURCE_STATE_COMMON;
                record.externalState = nullptr;
                record.cacheEntry = nullptr;
                record.hasFinalState = false;
                return record;
            }

            TextureRecord& TextureAt(RenderGraphTextureHandle handle)
            {
                if (!handle.IsValid() || handle.index >= textureCount_)
                {
                    throw std::out_of_range("Render graph texture handle is out of range.");
                }
                return textures_[handle.index];
            }

            const TextureRecord& TextureAt(RenderGraphTextureHandle handle) const
            {
                if (!handle.IsValid() || handle.index >= textureCount_)
                {
                    throw std::out_of_range("Render graph texture handle is out of range.");
                }
                return textures_[handle.index];
            }

            void RegisterUse(UINT passIndex, RenderGraphTextureHandle texture, RenderGraphAccess access)
            {
                if (!texture.IsValid())
                {
                    NEO_LOG_ERROR("RenderGraph", "Render graph use referenced an invalid texture handle.");
                    throw std::runtime_error("Render graph texture handle is invalid.");
                }
                if (passIndex >= passCount_)
                {
                    NEO_LOG_ERRORF("RenderGraph", "Render graph use referenced invalid pass index %u.", passIndex);
                    throw std::runtime_error("Render graph pass index is invalid.");
                }
                if (texture.index >= textureCount_)
                {
                    NEO_LOG_ERRORF("RenderGraph", "Render graph texture index %u is out of range.", texture.index);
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

            const std::vector<UINT>& BuildExecutionOrder()
            {
                if (edges_.size() < passCount_)
                {
                    edges_.resize(passCount_);
                }
                for (std::size_t index = 0; index < passCount_; ++index)
                {
                    edges_[index].clear();
                }
                if (indegree_.size() < passCount_)
                {
                    indegree_.resize(passCount_);
                }
                std::fill(indegree_.begin(), indegree_.begin() + passCount_, 0u);
                if (lastUsers_.size() < textureCount_)
                {
                    lastUsers_.resize(textureCount_);
                }
                for (std::size_t index = 0; index < textureCount_; ++index)
                {
                    lastUsers_[index].clear();
                }
                if (lastWriter_.size() < textureCount_)
                {
                    lastWriter_.resize(textureCount_);
                }
                std::fill(lastWriter_.begin(), lastWriter_.begin() + textureCount_, std::numeric_limits<UINT>::max());

                auto addDependency = [&](UINT before, UINT after)
                {
                    if (before == after || before == std::numeric_limits<UINT>::max())
                    {
                        return;
                    }

                    std::vector<UINT>& passEdges = edges_[before];
                    if (std::find(passEdges.begin(), passEdges.end(), after) == passEdges.end())
                    {
                        passEdges.push_back(after);
                        ++indegree_[after];
                    }
                };

                for (UINT passIndex = 0; passIndex < static_cast<UINT>(passCount_); ++passIndex)
                {
                    for (UINT dependency : passes_[passIndex].explicitDependencies)
                    {
                        addDependency(dependency, passIndex);
                    }
                }

                auto isWriteAccess = [](RenderGraphAccess access)
                {
                    return access == RenderGraphAccess::RenderTarget
                        || access == RenderGraphAccess::DepthWrite
                        || access == RenderGraphAccess::UnorderedAccess
                        || access == RenderGraphAccess::CopyDest;
                };

                for (UINT passIndex = 0; passIndex < static_cast<UINT>(passCount_); ++passIndex)
                {
                    for (const TextureUse& use : passes_[passIndex].uses)
                    {
                        if (use.textureIndex >= textureCount_)
                        {
                            continue;
                        }

                        if (isWriteAccess(use.access))
                        {
                            for (UINT userPass : lastUsers_[use.textureIndex])
                            {
                                addDependency(userPass, passIndex);
                            }
                            lastWriter_[use.textureIndex] = passIndex;
                        }
                        else
                        {
                            addDependency(lastWriter_[use.textureIndex], passIndex);
                        }

                        lastUsers_[use.textureIndex].push_back(passIndex);
                    }
                }

                executionOrder_.clear();
                executionOrder_.reserve(passCount_);
                if (queued_.size() < passCount_)
                {
                    queued_.resize(passCount_);
                }
                std::fill(queued_.begin(), queued_.begin() + passCount_, false);

                for (UINT scan = 0; scan < static_cast<UINT>(passCount_); ++scan)
                {
                    for (UINT passIndex = 0; passIndex < static_cast<UINT>(passCount_); ++passIndex)
                    {
                        if (!queued_[passIndex] && indegree_[passIndex] == 0)
                        {
                            queued_[passIndex] = true;
                            executionOrder_.push_back(passIndex);
                            for (UINT dependent : edges_[passIndex])
                            {
                                --indegree_[dependent];
                            }
                        }
                    }
                }

                if (executionOrder_.size() != passCount_)
                {
                    NEO_LOG_ERRORF("RenderGraph", "Render graph contains a cycle. Passes=%zu Ordered=%zu.", passCount_, executionOrder_.size());
                    throw std::runtime_error("Render graph contains a cyclic pass dependency.");
                }

                return executionOrder_;
            }

            Dx12Renderer& renderer_;
            std::vector<TextureRecord> textures_{};
            std::vector<PassRecord> passes_{};
            std::size_t textureCount_ = 0;
            std::size_t passCount_ = 0;
            std::vector<UINT> executionOrder_{};
            std::vector<D3D12_RESOURCE_BARRIER> barriers_{};
            std::vector<RenderGraphAccess> previousAccess_{};
            std::vector<bool> hasPreviousAccess_{};
            std::vector<std::vector<UINT>> edges_{};
            std::vector<UINT> indegree_{};
            std::vector<std::vector<UINT>> lastUsers_{};
            std::vector<UINT> lastWriter_{};
            std::vector<bool> queued_{};
        };

        struct SceneGraphResources
        {
            RenderGraphTextureHandle sceneColor{};
            RenderGraphTextureHandle scenePresentation{};
            RenderGraphTextureHandle sceneDepth{};
            RenderGraphTextureHandle gbufferAlbedo{};
            RenderGraphTextureHandle gbufferNormal{};
            RenderGraphTextureHandle gbufferMaterial{};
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
            autoExposureHistoryValid_ = false;
            autoExposureHistoryIndex_ = 0;
            autoExposureLastTimeSeconds_ = 0.0f;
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
