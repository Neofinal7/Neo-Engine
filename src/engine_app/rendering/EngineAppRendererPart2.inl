        void EnsureSceneResources(UINT width, UINT height)
        {
            width = std::max<UINT>(width, 1u);
            height = std::max<UINT>(height, 1u);

            if (sceneColorTexture_ != nullptr
                && sceneDepthTexture_ != nullptr
                && sceneLinearDepthTextures_[0] != nullptr
                && sceneLinearDepthTextures_[1] != nullptr
                && sceneGBufferAlbedoTexture_ != nullptr
                && sceneGBufferNormalTexture_ != nullptr
                && sceneGBufferMaterialTexture_ != nullptr
                && sceneVelocityTexture_ != nullptr
                && sceneTemporalTextures_[0] != nullptr
                && sceneTemporalTextures_[1] != nullptr
                && sceneWidth_ == width
                && sceneHeight_ == height)
            {
                return;
            }

            WaitForGpu();

            if (sceneColorDisplaySrvAllocated_)
            {
                descriptorAllocator_.Free(sceneSrvCpu_);
                sceneSrvCpu_ = {};
                sceneSrvGpu_ = {};
                sceneColorDisplaySrvAllocated_ = false;
            }

            auto releaseSceneDescriptor = [&](D3D12_CPU_DESCRIPTOR_HANDLE& cpuHandle, D3D12_GPU_DESCRIPTOR_HANDLE& gpuHandle)
                {
                    if (cpuHandle.ptr != 0)
                    {
                        sceneDescriptorAllocator_.Free(cpuHandle);
                        cpuHandle = {};
                        gpuHandle = {};
                    }
                };
            auto releaseSceneDescriptorRange = [&](D3D12_CPU_DESCRIPTOR_HANDLE& cpuHandle, D3D12_GPU_DESCRIPTOR_HANDLE& gpuHandle, UINT count)
                {
                    if (cpuHandle.ptr != 0)
                    {
                        sceneDescriptorAllocator_.FreeRange(cpuHandle, count);
                        cpuHandle = {};
                        gpuHandle = {};
                    }
                };

            releaseSceneDescriptor(sceneColorSceneSrvCpu_, sceneColorSceneSrvGpu_);
            releaseSceneDescriptor(sceneGBufferAlbedoSrvCpu_, sceneGBufferAlbedoSrvGpu_);
            releaseSceneDescriptor(sceneGBufferNormalSrvCpu_, sceneGBufferNormalSrvGpu_);
            releaseSceneDescriptor(sceneGBufferMaterialSrvCpu_, sceneGBufferMaterialSrvGpu_);
            releaseSceneDescriptor(sceneDepthSrvCpu_, sceneDepthSrvGpu_);
            for (std::size_t index = 0; index < sceneLinearDepthSrvCpu_.size(); ++index)
            {
                releaseSceneDescriptor(sceneLinearDepthSrvCpu_[index], sceneLinearDepthSrvGpu_[index]);
                releaseSceneDescriptorRange(sceneCameraVelocityDepthSrvTableCpu_[index], sceneCameraVelocityDepthSrvTableGpu_[index], 8);
                releaseSceneDescriptorRange(sceneLinearizeDepthUavTableCpu_[index], sceneLinearizeDepthUavTableGpu_[index], 5);
            }
            releaseSceneDescriptor(sceneVelocitySrvCpu_, sceneVelocitySrvGpu_);
            releaseSceneDescriptorRange(sceneCameraVelocityUavTableCpu_, sceneCameraVelocityUavTableGpu_, 8);
            releaseSceneDescriptorRange(sceneLinearizeDepthSrvTableCpu_, sceneLinearizeDepthSrvTableGpu_, 5);
            for (std::size_t index = 0; index < sceneTemporalHistorySrvTableCpu_.size(); ++index)
            {
                releaseSceneDescriptorRange(sceneTemporalHistorySrvTableCpu_[index], sceneTemporalHistorySrvTableGpu_[index], 10);
                releaseSceneDescriptorRange(sceneTemporalUavTableCpu_[index], sceneTemporalUavTableGpu_[index], 10);
                releaseSceneDescriptorRange(sceneTemporalSharpenSrvTableCpu_[index], sceneTemporalSharpenSrvTableGpu_[index], 10);
            }
            releaseSceneDescriptorRange(sceneTemporalSceneColorUavTableCpu_, sceneTemporalSceneColorUavTableGpu_, 10);

            sceneTextureId_ = 0;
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
            sceneTemporalConstantBuffer_.Reset();
            sceneCameraVelocityConstantBuffer_.Reset();
            sceneTemporalConstantBufferMapped_ = nullptr;
            sceneTemporalConstantBufferCapacity_ = 0;
            sceneCameraVelocityConstantBufferMapped_ = nullptr;
            sceneCameraVelocityConstantBufferCapacity_ = 0;
            for (auto& temporalTexture : sceneTemporalTextures_)
            {
                temporalTexture.Reset();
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
            colorDesc.Format = kSceneColorFormat;
            colorDesc.SampleDesc.Count = 1;
            colorDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            colorDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

            D3D12_CLEAR_VALUE colorClear{};
            colorClear.Format = kSceneColorFormat;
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
            sceneRtvHandle.ptr += sceneRtvDescriptorSize_;
            sceneVelocityRtv_ = sceneRtvHandle;
            sceneRtvHandle.ptr += sceneRtvDescriptorSize_;
            sceneTemporalRtvs_[0] = sceneRtvHandle;
            sceneRtvHandle.ptr += sceneRtvDescriptorSize_;
            sceneTemporalRtvs_[1] = sceneRtvHandle;

            D3D12_RESOURCE_DESC gBufferDesc = colorDesc;
            gBufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            gBufferDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE gBufferClear = colorClear;
            gBufferClear.Format = DXGI_FORMAT_R8G8B8A8_UNORM;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &gBufferDesc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    &gBufferClear,
                    IID_PPV_ARGS(&sceneGBufferAlbedoTexture_)),
                "Failed to create scene albedo texture.");
            device_->CreateRenderTargetView(sceneGBufferAlbedoTexture_.Get(), nullptr, sceneGBufferAlbedoRtv_);

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &gBufferDesc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    &gBufferClear,
                    IID_PPV_ARGS(&sceneGBufferNormalTexture_)),
                "Failed to create scene normal texture.");
            device_->CreateRenderTargetView(sceneGBufferNormalTexture_.Get(), nullptr, sceneGBufferNormalRtv_);

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &gBufferDesc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    &gBufferClear,
                    IID_PPV_ARGS(&sceneGBufferMaterialTexture_)),
                "Failed to create scene material texture.");
            device_->CreateRenderTargetView(sceneGBufferMaterialTexture_.Get(), nullptr, sceneGBufferMaterialRtv_);

            D3D12_RESOURCE_DESC velocityDesc = colorDesc;
            velocityDesc.Format = kSceneVelocityFormat;
            velocityDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            D3D12_CLEAR_VALUE velocityClear{};
            velocityClear.Format = kSceneVelocityFormat;
            velocityClear.Color[0] = 0.0f;
            velocityClear.Color[1] = 0.0f;
            velocityClear.Color[2] = 0.0f;
            velocityClear.Color[3] = 0.0f;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &velocityDesc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    &velocityClear,
                    IID_PPV_ARGS(&sceneVelocityTexture_)),
                "Failed to create scene velocity texture.");
            D3D12_RENDER_TARGET_VIEW_DESC velocityRtvDesc{};
            velocityRtvDesc.Format = kSceneVelocityFormat;
            velocityRtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            device_->CreateRenderTargetView(sceneVelocityTexture_.Get(), &velocityRtvDesc, sceneVelocityRtv_);

            D3D12_RESOURCE_DESC linearDepthDesc = colorDesc;
            linearDepthDesc.Format = kSceneLinearDepthFormat;
            linearDepthDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            D3D12_CLEAR_VALUE linearDepthClear{};
            linearDepthClear.Format = kSceneLinearDepthFormat;
            linearDepthClear.Color[0] = 0.0f;
            linearDepthClear.Color[1] = 0.0f;
            linearDepthClear.Color[2] = 0.0f;
            linearDepthClear.Color[3] = 0.0f;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &linearDepthDesc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    &linearDepthClear,
                    IID_PPV_ARGS(&sceneLinearDepthTextures_[0])),
                "Failed to create scene linear depth texture 0.");

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &linearDepthDesc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    &linearDepthClear,
                    IID_PPV_ARGS(&sceneLinearDepthTextures_[1])),
                "Failed to create scene linear depth texture 1.");

            D3D12_RESOURCE_DESC temporalDesc = colorDesc;
            temporalDesc.Format = kSceneTemporalFormat;
            temporalDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            D3D12_CLEAR_VALUE temporalClear{};
            temporalClear.Format = kSceneTemporalFormat;
            temporalClear.Color[0] = 0.0f;
            temporalClear.Color[1] = 0.0f;
            temporalClear.Color[2] = 0.0f;
            temporalClear.Color[3] = 0.0f;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &temporalDesc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    &temporalClear,
                    IID_PPV_ARGS(&sceneTemporalTextures_[0])),
                "Failed to create scene temporal texture 0.");
            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &temporalDesc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    &temporalClear,
                    IID_PPV_ARGS(&sceneTemporalTextures_[1])),
                "Failed to create scene temporal texture 1.");
            D3D12_RENDER_TARGET_VIEW_DESC temporalRtvDesc{};
            temporalRtvDesc.Format = kSceneTemporalFormat;
            temporalRtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            device_->CreateRenderTargetView(sceneTemporalTextures_[0].Get(), &temporalRtvDesc, sceneTemporalRtvs_[0]);
            device_->CreateRenderTargetView(sceneTemporalTextures_[1].Get(), &temporalRtvDesc, sceneTemporalRtvs_[1]);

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
            depthClear.DepthStencil.Depth = 0.0f;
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
            D3D12_SHADER_RESOURCE_VIEW_DESC sceneColorSrvDesc{};
            sceneColorSrvDesc.Format = kSceneColorFormat;
            sceneColorSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            sceneColorSrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sceneColorSrvDesc.Texture2D.MipLevels = 1;
            device_->CreateShaderResourceView(sceneColorTexture_.Get(), &sceneColorSrvDesc, sceneSrvCpu_);
            sceneTextureId_ = static_cast<ImTextureID>(sceneSrvGpu_.ptr);
            sceneColorDisplaySrvAllocated_ = true;

            sceneDescriptorAllocator_.Allocate(&sceneColorSceneSrvCpu_, &sceneColorSceneSrvGpu_);
            device_->CreateShaderResourceView(sceneColorTexture_.Get(), &sceneColorSrvDesc, sceneColorSceneSrvCpu_);

            D3D12_UNORDERED_ACCESS_VIEW_DESC sceneColorUavDesc{};
            sceneColorUavDesc.Format = kSceneColorFormat;
            sceneColorUavDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;

            D3D12_SHADER_RESOURCE_VIEW_DESC gBufferSrvDesc{};
            gBufferSrvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            gBufferSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            gBufferSrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            gBufferSrvDesc.Texture2D.MipLevels = 1;

            sceneDescriptorAllocator_.Allocate(&sceneGBufferAlbedoSrvCpu_, &sceneGBufferAlbedoSrvGpu_);
            device_->CreateShaderResourceView(sceneGBufferAlbedoTexture_.Get(), &gBufferSrvDesc, sceneGBufferAlbedoSrvCpu_);

            sceneDescriptorAllocator_.Allocate(&sceneGBufferNormalSrvCpu_, &sceneGBufferNormalSrvGpu_);
            device_->CreateShaderResourceView(sceneGBufferNormalTexture_.Get(), &gBufferSrvDesc, sceneGBufferNormalSrvCpu_);

            sceneDescriptorAllocator_.Allocate(&sceneGBufferMaterialSrvCpu_, &sceneGBufferMaterialSrvGpu_);
            device_->CreateShaderResourceView(sceneGBufferMaterialTexture_.Get(), &gBufferSrvDesc, sceneGBufferMaterialSrvCpu_);

            sceneDescriptorAllocator_.Allocate(&sceneDepthSrvCpu_, &sceneDepthSrvGpu_);
            D3D12_SHADER_RESOURCE_VIEW_DESC depthSrvDesc{};
            depthSrvDesc.Format = DXGI_FORMAT_R32_FLOAT;
            depthSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            depthSrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            depthSrvDesc.Texture2D.MipLevels = 1;
            device_->CreateShaderResourceView(sceneDepthTexture_.Get(), &depthSrvDesc, sceneDepthSrvCpu_);

            D3D12_SHADER_RESOURCE_VIEW_DESC linearDepthSrvDesc{};
            linearDepthSrvDesc.Format = kSceneLinearDepthFormat;
            linearDepthSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            linearDepthSrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            linearDepthSrvDesc.Texture2D.MipLevels = 1;
            for (std::size_t index = 0; index < sceneLinearDepthTextures_.size(); ++index)
            {
                sceneDescriptorAllocator_.Allocate(&sceneLinearDepthSrvCpu_[index], &sceneLinearDepthSrvGpu_[index]);
                device_->CreateShaderResourceView(sceneLinearDepthTextures_[index].Get(), &linearDepthSrvDesc, sceneLinearDepthSrvCpu_[index]);
            }

            sceneDescriptorAllocator_.Allocate(&sceneVelocitySrvCpu_, &sceneVelocitySrvGpu_);
            D3D12_SHADER_RESOURCE_VIEW_DESC velocitySrvDesc{};
            velocitySrvDesc.Format = kSceneVelocityFormat;
            velocitySrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            velocitySrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            velocitySrvDesc.Texture2D.MipLevels = 1;
            device_->CreateShaderResourceView(sceneVelocityTexture_.Get(), &velocitySrvDesc, sceneVelocitySrvCpu_);

            D3D12_SHADER_RESOURCE_VIEW_DESC temporalSrvDesc{};
            temporalSrvDesc.Format = kSceneTemporalFormat;
            temporalSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            temporalSrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            temporalSrvDesc.Texture2D.MipLevels = 1;

            D3D12_UNORDERED_ACCESS_VIEW_DESC temporalUavDesc{};
            temporalUavDesc.Format = kSceneTemporalFormat;
            temporalUavDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;

            D3D12_UNORDERED_ACCESS_VIEW_DESC velocityUavDesc{};
            velocityUavDesc.Format = kSceneVelocityFormat;
            velocityUavDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;

            D3D12_UNORDERED_ACCESS_VIEW_DESC linearDepthUavDesc{};
            linearDepthUavDesc.Format = kSceneLinearDepthFormat;
            linearDepthUavDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;

            auto offsetCpu = [&](D3D12_CPU_DESCRIPTOR_HANDLE handle, UINT offset)
                {
                    handle.ptr += static_cast<SIZE_T>(offset) * static_cast<SIZE_T>(sceneSrvDescriptorSize_);
                    return handle;
                };

            for (std::size_t index = 0; index < sceneTemporalTextures_.size(); ++index)
            {
                sceneDescriptorAllocator_.AllocateRange(10, &sceneTemporalHistorySrvTableCpu_[index], &sceneTemporalHistorySrvTableGpu_[index]);
                device_->CreateShaderResourceView(sceneVelocityTexture_.Get(), &velocitySrvDesc, offsetCpu(sceneTemporalHistorySrvTableCpu_[index], 0));
                device_->CreateShaderResourceView(sceneColorTexture_.Get(), &sceneColorSrvDesc, offsetCpu(sceneTemporalHistorySrvTableCpu_[index], 1));
                device_->CreateShaderResourceView(sceneTemporalTextures_[index].Get(), &temporalSrvDesc, offsetCpu(sceneTemporalHistorySrvTableCpu_[index], 2));
                device_->CreateShaderResourceView(sceneLinearDepthTextures_[index].Get(), &linearDepthSrvDesc, offsetCpu(sceneTemporalHistorySrvTableCpu_[index], 3));
                device_->CreateShaderResourceView(sceneLinearDepthTextures_[index ^ 1ull].Get(), &linearDepthSrvDesc, offsetCpu(sceneTemporalHistorySrvTableCpu_[index], 4));

                sceneDescriptorAllocator_.AllocateRange(10, &sceneTemporalUavTableCpu_[index], &sceneTemporalUavTableGpu_[index]);
                device_->CreateUnorderedAccessView(sceneTemporalTextures_[index].Get(), nullptr, &temporalUavDesc, sceneTemporalUavTableCpu_[index]);

                sceneDescriptorAllocator_.AllocateRange(10, &sceneTemporalSharpenSrvTableCpu_[index], &sceneTemporalSharpenSrvTableGpu_[index]);
                device_->CreateShaderResourceView(sceneTemporalTextures_[index].Get(), &temporalSrvDesc, sceneTemporalSharpenSrvTableCpu_[index]);

                sceneDescriptorAllocator_.AllocateRange(8, &sceneCameraVelocityDepthSrvTableCpu_[index], &sceneCameraVelocityDepthSrvTableGpu_[index]);
                device_->CreateShaderResourceView(sceneLinearDepthTextures_[index].Get(), &linearDepthSrvDesc, sceneCameraVelocityDepthSrvTableCpu_[index]);

                sceneDescriptorAllocator_.AllocateRange(5, &sceneLinearizeDepthUavTableCpu_[index], &sceneLinearizeDepthUavTableGpu_[index]);
                device_->CreateUnorderedAccessView(sceneLinearDepthTextures_[index].Get(), nullptr, &linearDepthUavDesc, sceneLinearizeDepthUavTableCpu_[index]);
            }

            sceneDescriptorAllocator_.AllocateRange(10, &sceneTemporalSceneColorUavTableCpu_, &sceneTemporalSceneColorUavTableGpu_);
            device_->CreateUnorderedAccessView(sceneColorTexture_.Get(), nullptr, &sceneColorUavDesc, sceneTemporalSceneColorUavTableCpu_);

            sceneDescriptorAllocator_.AllocateRange(8, &sceneCameraVelocityUavTableCpu_, &sceneCameraVelocityUavTableGpu_);
            device_->CreateUnorderedAccessView(sceneVelocityTexture_.Get(), nullptr, &velocityUavDesc, sceneCameraVelocityUavTableCpu_);

            sceneDescriptorAllocator_.AllocateRange(5, &sceneLinearizeDepthSrvTableCpu_, &sceneLinearizeDepthSrvTableGpu_);
            device_->CreateShaderResourceView(sceneDepthTexture_.Get(), &depthSrvDesc, sceneLinearizeDepthSrvTableCpu_);

            sceneTextureId_ = static_cast<ImTextureID>(sceneSrvGpu_.ptr);
            ResetTemporalHistory();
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
            taaHistoryValid_ = false;
        }

        void ResetTemporalHistoryImpl()
        {
            taaHistoryValid_ = false;
            cachedViewProjValid_ = false;
            taaFrameIndex_ = 0;
            taaJitterX_ = 0.5f;
            taaJitterY_ = 0.5f;
            taaJitterDeltaX_ = 0.0f;
            taaJitterDeltaY_ = 0.0f;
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

