// GPU-driven frustum culling resources, Hi-Z depth pyramid compute pipeline,
// conservative transformed AABB bounds, hardware wave compaction, and indirect geometry command recording.
// This file is included by EngineAppRendererPart1.inl. Do not compile it separately.

        static constexpr UINT kGpuFrustumCullSrvDescriptorsPerFrame = 3;
        static constexpr UINT kGpuFrustumCullUavDescriptorsPerFrame = 3;

        static D3D12_CPU_DESCRIPTOR_HANDLE OffsetSceneDescriptor(
            D3D12_CPU_DESCRIPTOR_HANDLE handle,
            UINT descriptorSize,
            UINT offset)
        {
            handle.ptr += static_cast<SIZE_T>(descriptorSize) * static_cast<SIZE_T>(offset);
            return handle;
        }

        static D3D12_GPU_DESCRIPTOR_HANDLE OffsetSceneDescriptor(
            D3D12_GPU_DESCRIPTOR_HANDLE handle,
            UINT descriptorSize,
            UINT offset)
        {
            handle.ptr += static_cast<UINT64>(descriptorSize) * static_cast<UINT64>(offset);
            return handle;
        }

        void CreateGpuFrustumCullingPipeline()
        {
            if (sceneFrustumCullPso_ != nullptr && sceneGeometryIndirectCommandSignature_ != nullptr && sceneHiZPso_ != nullptr)
            {
                gpuFrustumCullingEnabled_ = true;
                return;
            }

            const std::string shaderSource = loadRendererShaderSource("FrustumCull.hlsl");
            std::string errorMessage;
            const CompiledShader frustumCullShader = CompileShaderDxil(
                shaderSource,
                "EmbeddedFrustumCullCS",
                "main",
                "cs_6_6",
                &errorMessage);
            if (frustumCullShader.bytecode == nullptr)
            {
                throw std::runtime_error(errorMessage.empty() ? "Failed to compile GPU frustum-culling shader." : errorMessage);
            }

            D3D12_DESCRIPTOR_RANGE frustumCullSrvRanges[kGpuFrustumCullSrvDescriptorsPerFrame]{};
            for (UINT index = 0; index < kGpuFrustumCullSrvDescriptorsPerFrame; ++index)
            {
                frustumCullSrvRanges[index].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
                frustumCullSrvRanges[index].NumDescriptors = 1;
                frustumCullSrvRanges[index].BaseShaderRegister = index;
                frustumCullSrvRanges[index].OffsetInDescriptorsFromTableStart = index == 0
                    ? 0
                    : D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
            }

            D3D12_DESCRIPTOR_RANGE frustumCullUavRanges[kGpuFrustumCullUavDescriptorsPerFrame]{};
            for (UINT index = 0; index < kGpuFrustumCullUavDescriptorsPerFrame; ++index)
            {
                frustumCullUavRanges[index].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
                frustumCullUavRanges[index].NumDescriptors = 1;
                frustumCullUavRanges[index].BaseShaderRegister = index;
                frustumCullUavRanges[index].OffsetInDescriptorsFromTableStart = index == 0
                    ? 0
                    : D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
            }

            D3D12_ROOT_PARAMETER frustumCullRootParameters[3]{};
            frustumCullRootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            frustumCullRootParameters[0].Descriptor.ShaderRegister = 0;
            frustumCullRootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            frustumCullRootParameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            frustumCullRootParameters[1].DescriptorTable.NumDescriptorRanges = static_cast<UINT>(std::size(frustumCullSrvRanges));
            frustumCullRootParameters[1].DescriptorTable.pDescriptorRanges = frustumCullSrvRanges;
            frustumCullRootParameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            frustumCullRootParameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            frustumCullRootParameters[2].DescriptorTable.NumDescriptorRanges = static_cast<UINT>(std::size(frustumCullUavRanges));
            frustumCullRootParameters[2].DescriptorTable.pDescriptorRanges = frustumCullUavRanges;
            frustumCullRootParameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

            D3D12_STATIC_SAMPLER_DESC pointClampSampler{};
            pointClampSampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
            pointClampSampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            pointClampSampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            pointClampSampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            pointClampSampler.MipLODBias = 0.0f;
            pointClampSampler.MaxAnisotropy = 1;
            pointClampSampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            pointClampSampler.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK;
            pointClampSampler.MinLOD = 0.0f;
            pointClampSampler.MaxLOD = D3D12_FLOAT32_MAX;
            pointClampSampler.ShaderRegister = 0;
            pointClampSampler.RegisterSpace = 0;
            pointClampSampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

            D3D12_ROOT_SIGNATURE_DESC frustumCullRootSignatureDesc{};
            frustumCullRootSignatureDesc.NumParameters = static_cast<UINT>(std::size(frustumCullRootParameters));
            frustumCullRootSignatureDesc.pParameters = frustumCullRootParameters;
            frustumCullRootSignatureDesc.NumStaticSamplers = 1;
            frustumCullRootSignatureDesc.pStaticSamplers = &pointClampSampler;
            frustumCullRootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

            ValidateShaderRootSignature(
                frustumCullShader,
                D3D12_SHADER_VISIBILITY_ALL,
                frustumCullRootSignatureDesc,
                "GPU frustum-culling root signature");

            ComPtr<ID3DBlob> rootSignatureBlob;
            ComPtr<ID3DBlob> rootSignatureError;
            ThrowIfFailed(
                D3D12SerializeRootSignature(
                    &frustumCullRootSignatureDesc,
                    D3D_ROOT_SIGNATURE_VERSION_1,
                    &rootSignatureBlob,
                    &rootSignatureError),
                "Failed to serialize GPU frustum-culling root signature.");
            ThrowIfFailed(
                device_->CreateRootSignature(
                    0,
                    rootSignatureBlob->GetBufferPointer(),
                    rootSignatureBlob->GetBufferSize(),
                    IID_PPV_ARGS(&sceneFrustumCullRootSignature_)),
                "Failed to create GPU frustum-culling root signature.");

            D3D12_COMPUTE_PIPELINE_STATE_DESC computePipelineDesc{};
            computePipelineDesc.pRootSignature = sceneFrustumCullRootSignature_.Get();
            computePipelineDesc.CS =
            {
                frustumCullShader.bytecode->GetBufferPointer(),
                frustumCullShader.bytecode->GetBufferSize()
            };
            ThrowIfFailed(
                device_->CreateComputePipelineState(
                    &computePipelineDesc,
                    IID_PPV_ARGS(&sceneFrustumCullPso_)),
                "Failed to create GPU frustum-culling pipeline state.");

            D3D12_INDIRECT_ARGUMENT_DESC indirectArguments[2]{};
            indirectArguments[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT_BUFFER_VIEW;
            indirectArguments[0].ConstantBufferView.RootParameterIndex = 1;
            indirectArguments[1].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;

            D3D12_COMMAND_SIGNATURE_DESC commandSignatureDesc{};
            commandSignatureDesc.ByteStride = static_cast<UINT>(sizeof(GpuIndirectGeometryCommand));
            commandSignatureDesc.NumArgumentDescs = static_cast<UINT>(std::size(indirectArguments));
            commandSignatureDesc.pArgumentDescs = indirectArguments;
            commandSignatureDesc.NodeMask = 0;
            ThrowIfFailed(
                device_->CreateCommandSignature(
                    &commandSignatureDesc,
                    sceneGeometryRootSignature_.Get(),
                    IID_PPV_ARGS(&sceneGeometryIndirectCommandSignature_)),
                "Failed to create GPU geometry indirect command signature.");

            if (!sceneFrustumCullDescriptorsAllocated_)
            {
                sceneDescriptorAllocator_.AllocateRange(
                    kGpuFrustumCullSrvDescriptorsPerFrame * static_cast<UINT>(kSceneRenderSlotCount),
                    &sceneFrustumCullSrvRangeCpu_,
                    &sceneFrustumCullSrvRangeGpu_);
                sceneDescriptorAllocator_.AllocateRange(
                    kGpuFrustumCullUavDescriptorsPerFrame * static_cast<UINT>(kSceneRenderSlotCount),
                    &sceneFrustumCullUavRangeCpu_,
                    &sceneFrustumCullUavRangeGpu_);
                sceneFrustumCullDescriptorsAllocated_ = true;
            }

            sceneFrustumCullShader_ = frustumCullShader.bytecode;

            // Create Hi-Z compute pipeline
            if (sceneHiZPso_ == nullptr)
            {
                const std::string hiZShaderSource = loadRendererShaderSource("HiZBuild.hlsl");
                std::string hiZErrorMessage;
                const CompiledShader hiZShader = CompileShaderDxil(
                    hiZShaderSource,
                    "EmbeddedHiZBuildCS",
                    "main",
                    "cs_6_6",
                    &hiZErrorMessage);
                if (hiZShader.bytecode == nullptr)
                {
                    throw std::runtime_error(hiZErrorMessage.empty() ? "Failed to compile Hi-Z downsampling shader." : hiZErrorMessage);
                }

                D3D12_DESCRIPTOR_RANGE hiZSrvRange{};
                hiZSrvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
                hiZSrvRange.NumDescriptors = 1;
                hiZSrvRange.BaseShaderRegister = 0;
                hiZSrvRange.OffsetInDescriptorsFromTableStart = 0;

                D3D12_DESCRIPTOR_RANGE hiZUavRange{};
                hiZUavRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
                hiZUavRange.NumDescriptors = 1;
                hiZUavRange.BaseShaderRegister = 0;
                hiZUavRange.OffsetInDescriptorsFromTableStart = 0;

                D3D12_ROOT_PARAMETER hiZRootParameters[3]{};
                hiZRootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
                hiZRootParameters[0].Constants.ShaderRegister = 0;
                hiZRootParameters[0].Constants.RegisterSpace = 0;
                hiZRootParameters[0].Constants.Num32BitValues = static_cast<UINT>(sizeof(HiZConstants) / sizeof(UINT32));
                hiZRootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

                hiZRootParameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                hiZRootParameters[1].DescriptorTable.NumDescriptorRanges = 1;
                hiZRootParameters[1].DescriptorTable.pDescriptorRanges = &hiZSrvRange;
                hiZRootParameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

                hiZRootParameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                hiZRootParameters[2].DescriptorTable.NumDescriptorRanges = 1;
                hiZRootParameters[2].DescriptorTable.pDescriptorRanges = &hiZUavRange;
                hiZRootParameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

                D3D12_ROOT_SIGNATURE_DESC hiZRootSignatureDesc{};
                hiZRootSignatureDesc.NumParameters = static_cast<UINT>(std::size(hiZRootParameters));
                hiZRootSignatureDesc.pParameters = hiZRootParameters;
                hiZRootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

                ComPtr<ID3DBlob> hiZBlob;
                ComPtr<ID3DBlob> hiZError;
                ThrowIfFailed(
                    D3D12SerializeRootSignature(
                        &hiZRootSignatureDesc,
                        D3D_ROOT_SIGNATURE_VERSION_1,
                        &hiZBlob,
                        &hiZError),
                    "Failed to serialize Hi-Z root signature.");
                ThrowIfFailed(
                    device_->CreateRootSignature(
                        0,
                        hiZBlob->GetBufferPointer(),
                        hiZBlob->GetBufferSize(),
                        IID_PPV_ARGS(&sceneHiZRootSignature_)),
                    "Failed to create Hi-Z root signature.");

                D3D12_COMPUTE_PIPELINE_STATE_DESC hiZPsoDesc{};
                hiZPsoDesc.pRootSignature = sceneHiZRootSignature_.Get();
                hiZPsoDesc.CS =
                {
                    hiZShader.bytecode->GetBufferPointer(),
                    hiZShader.bytecode->GetBufferSize()
                };
                ThrowIfFailed(
                    device_->CreateComputePipelineState(
                        &hiZPsoDesc,
                        IID_PPV_ARGS(&sceneHiZPso_)),
                    "Failed to create Hi-Z pipeline state.");

                sceneHiZShader_ = hiZShader.bytecode;
            }

            gpuFrustumCullingEnabled_ = true;
            NEO_LOG_INFO("Shaders", "GPU frustum-culling compute, Hi-Z pyramid, and indirect geometry pipelines created.");
        }

        void EnsureSceneHiZ(UINT width, UINT height)
        {
            width = std::max(1u, width);
            height = std::max(1u, height);

            const UINT maxDim = std::max(width, height);
            UINT mipLevels = 1;
            while ((1u << mipLevels) <= maxDim && mipLevels < kMaxHiZMipLevels)
            {
                ++mipLevels;
            }
            mipLevels = std::min(mipLevels, kMaxHiZMipLevels);

            if (sceneHiZTexture_ != nullptr
                && sceneHiZWidth_ == width
                && sceneHiZHeight_ == height
                && sceneHiZMipLevels_ == mipLevels)
            {
                return;
            }

            if (sceneHiZDescriptorsAllocated_)
            {
                sceneDescriptorAllocator_.FreeRange(
                    sceneHiZSrvRangeCpu_,
                    1 + kMaxHiZMipLevels);
                sceneDescriptorAllocator_.FreeRange(
                    sceneHiZUavRangeCpu_,
                    kMaxHiZMipLevels);
                sceneHiZDescriptorsAllocated_ = false;
            }

            if (sceneHiZTexture_ != nullptr)
            {
                frameUploadGarbage_[frameIndex_].push_back(sceneHiZTexture_);
                sceneHiZTexture_.Reset();
            }
            sceneHiZWidth_ = width;
            sceneHiZHeight_ = height;
            sceneHiZMipLevels_ = mipLevels;

            D3D12_HEAP_PROPERTIES heapProps{};
            heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

            D3D12_RESOURCE_DESC hiZDesc{};
            hiZDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            hiZDesc.Width = sceneHiZWidth_;
            hiZDesc.Height = sceneHiZHeight_;
            hiZDesc.DepthOrArraySize = 1;
            hiZDesc.MipLevels = static_cast<UINT16>(sceneHiZMipLevels_);
            hiZDesc.Format = DXGI_FORMAT_R32_FLOAT;
            hiZDesc.SampleDesc.Count = 1;
            hiZDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            hiZDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &hiZDesc,
                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                    nullptr,
                    IID_PPV_ARGS(&sceneHiZTexture_)),
                "Failed to create scene Hi-Z texture.");

            sceneHiZState_ = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

            sceneDescriptorAllocator_.AllocateRange(
                1 + kMaxHiZMipLevels,
                &sceneHiZSrvRangeCpu_,
                &sceneHiZSrvRangeGpu_);
            sceneDescriptorAllocator_.AllocateRange(
                kMaxHiZMipLevels,
                &sceneHiZUavRangeCpu_,
                &sceneHiZUavRangeGpu_);
            sceneHiZDescriptorsAllocated_ = true;

            // Full texture SRV (all mips) at index 0
            D3D12_SHADER_RESOURCE_VIEW_DESC fullSrvDesc{};
            fullSrvDesc.Format = DXGI_FORMAT_R32_FLOAT;
            fullSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            fullSrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            fullSrvDesc.Texture2D.MostDetailedMip = 0;
            fullSrvDesc.Texture2D.MipLevels = sceneHiZMipLevels_;
            fullSrvDesc.Texture2D.PlaneSlice = 0;
            fullSrvDesc.Texture2D.ResourceMinLODClamp = 0.0f;
            device_->CreateShaderResourceView(
                sceneHiZTexture_.Get(),
                &fullSrvDesc,
                sceneHiZSrvRangeCpu_);

            // Per-mip SRVs at indices 1 .. mipLevels
            for (UINT mip = 0; mip < sceneHiZMipLevels_; ++mip)
            {
                D3D12_SHADER_RESOURCE_VIEW_DESC mipSrvDesc{};
                mipSrvDesc.Format = DXGI_FORMAT_R32_FLOAT;
                mipSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                mipSrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                mipSrvDesc.Texture2D.MostDetailedMip = mip;
                mipSrvDesc.Texture2D.MipLevels = 1;
                mipSrvDesc.Texture2D.PlaneSlice = 0;
                mipSrvDesc.Texture2D.ResourceMinLODClamp = 0.0f;
                device_->CreateShaderResourceView(
                    sceneHiZTexture_.Get(),
                    &mipSrvDesc,
                    OffsetSceneDescriptor(sceneHiZSrvRangeCpu_, sceneSrvDescriptorSize_, 1 + mip));
            }

            // Per-mip UAVs at indices 0 .. mipLevels-1
            for (UINT mip = 0; mip < sceneHiZMipLevels_; ++mip)
            {
                D3D12_UNORDERED_ACCESS_VIEW_DESC mipUavDesc{};
                mipUavDesc.Format = DXGI_FORMAT_R32_FLOAT;
                mipUavDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                mipUavDesc.Texture2D.MipSlice = mip;
                mipUavDesc.Texture2D.PlaneSlice = 0;
                device_->CreateUnorderedAccessView(
                    sceneHiZTexture_.Get(),
                    nullptr,
                    &mipUavDesc,
                    OffsetSceneDescriptor(sceneHiZUavRangeCpu_, sceneSrvDescriptorSize_, mip));
            }
        }

        void RecordHiZBuild()
        {
            if (sceneHiZTexture_ == nullptr || sceneDepthTexture_ == nullptr || sceneHiZPso_ == nullptr || sceneHiZMipLevels_ == 0)
            {
                return;
            }

            GpuTimingScope hiZScope(*this, "Hi-Z Depth Pyramid");

            // The render graph declares this pass as a depth read and performs
            // the scene-depth transition before invoking this callback. Do not
            // transition it again here using sceneDepthState_, which is only
            // updated after the graph finishes and can describe the previous
            // pass/frame rather than the state already active on the command list.

            SetTrackedDescriptorHeap(sceneSrvHeap_.Get());
            commandList_->SetComputeRootSignature(sceneHiZRootSignature_.Get());
            commandList_->SetPipelineState(sceneHiZPso_.Get());

            // Mip 0: Transition Subresource 0 of sceneHiZTexture_ from NON_PIXEL_SHADER_RESOURCE to UNORDERED_ACCESS
            {
                const D3D12_RESOURCE_BARRIER mip0Barrier = TransitionBarrierSubresource(
                    sceneHiZTexture_.Get(),
                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                    0);
                commandList_->ResourceBarrier(1, &mip0Barrier);

                HiZConstants constants{};
                constants.srcSize[0] = sceneWidth_;
                constants.srcSize[1] = sceneHeight_;
                constants.dstSize[0] = sceneHiZWidth_;
                constants.dstSize[1] = sceneHiZHeight_;
                constants.srcTexelSize[0] = sceneWidth_ > 0 ? 1.0f / static_cast<float>(sceneWidth_) : 0.0f;
                constants.srcTexelSize[1] = sceneHeight_ > 0 ? 1.0f / static_cast<float>(sceneHeight_) : 0.0f;

                commandList_->SetComputeRoot32BitConstants(0, sizeof(HiZConstants) / sizeof(UINT32), &constants, 0);
                commandList_->SetComputeRootDescriptorTable(1, sceneDepthSrvGpu_);
                commandList_->SetComputeRootDescriptorTable(2, OffsetSceneDescriptor(sceneHiZUavRangeGpu_, sceneSrvDescriptorSize_, 0));

                const UINT groupsX = (sceneHiZWidth_ + 7u) / 8u;
                const UINT groupsY = (sceneHiZHeight_ + 7u) / 8u;
                commandList_->Dispatch(groupsX, groupsY, 1);
            }

            // Mips 1 .. mipLevels-1: Downsample from Mip m-1 to Mip m
            UINT currentSrcWidth = sceneHiZWidth_;
            UINT currentSrcHeight = sceneHiZHeight_;
            for (UINT mip = 1; mip < sceneHiZMipLevels_; ++mip)
            {
                const D3D12_RESOURCE_BARRIER barriers[2] =
                {
                    TransitionBarrierSubresource(
                        sceneHiZTexture_.Get(),
                        D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                        mip - 1),
                    TransitionBarrierSubresource(
                        sceneHiZTexture_.Get(),
                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                        D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                        mip)
                };
                commandList_->ResourceBarrier(2, barriers);

                const UINT currentDstWidth = std::max(1u, currentSrcWidth / 2u);
                const UINT currentDstHeight = std::max(1u, currentSrcHeight / 2u);

                HiZConstants constants{};
                constants.srcSize[0] = currentSrcWidth;
                constants.srcSize[1] = currentSrcHeight;
                constants.dstSize[0] = currentDstWidth;
                constants.dstSize[1] = currentDstHeight;
                constants.srcTexelSize[0] = currentSrcWidth > 0 ? 1.0f / static_cast<float>(currentSrcWidth) : 0.0f;
                constants.srcTexelSize[1] = currentSrcHeight > 0 ? 1.0f / static_cast<float>(currentSrcHeight) : 0.0f;

                commandList_->SetComputeRoot32BitConstants(0, sizeof(HiZConstants) / sizeof(UINT32), &constants, 0);
                commandList_->SetComputeRootDescriptorTable(1, OffsetSceneDescriptor(sceneHiZSrvRangeGpu_, sceneSrvDescriptorSize_, mip));
                commandList_->SetComputeRootDescriptorTable(2, OffsetSceneDescriptor(sceneHiZUavRangeGpu_, sceneSrvDescriptorSize_, mip));

                const UINT groupsX = (currentDstWidth + 7u) / 8u;
                const UINT groupsY = (currentDstHeight + 7u) / 8u;
                commandList_->Dispatch(groupsX, groupsY, 1);

                currentSrcWidth = currentDstWidth;
                currentSrcHeight = currentDstHeight;
            }

            // Final transition of last mip from UNORDERED_ACCESS to NON_PIXEL_SHADER_RESOURCE
            {
                const D3D12_RESOURCE_BARRIER lastMipBarrier = TransitionBarrierSubresource(
                    sceneHiZTexture_.Get(),
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                    sceneHiZMipLevels_ - 1);
                commandList_->ResourceBarrier(1, &lastMipBarrier);
            }

            sceneHiZState_ = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        }

        bool EnsureGpuFrustumCullDefaultBufferCapacity(
            ComPtr<ID3D12Resource>& resource,
            UINT& capacityBytes,
            UINT requiredBytes,
            UINT allocationAlignmentBytes,
            D3D12_RESOURCE_FLAGS flags,
            D3D12_RESOURCE_STATES initialState,
            const char* description)
        {
            requiredBytes = std::max(1u, requiredBytes);
            allocationAlignmentBytes = std::max(1u, allocationAlignmentBytes);
            if (requiredBytes <= capacityBytes && resource != nullptr)
            {
                return false;
            }

            const UINT doubledCapacity = capacityBytes == 0
                ? 256u
                : (capacityBytes > std::numeric_limits<UINT>::max() / 2u
                    ? std::numeric_limits<UINT>::max()
                    : capacityBytes * 2u);
            const UINT newCapacity = AlignCapacity(
                std::max(requiredBytes, doubledCapacity),
                allocationAlignmentBytes,
                "GPU frustum-culling buffer capacity alignment overflow.");
            if (newCapacity < requiredBytes)
            {
                throw std::overflow_error("GPU frustum-culling buffer capacity overflow.");
            }

            if (resource != nullptr)
            {
                frameUploadGarbage_[frameIndex_].push_back(resource);
                resource.Reset();
            }

            D3D12_HEAP_PROPERTIES heapProperties{};
            heapProperties.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC resourceDesc{};
            resourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            resourceDesc.Width = newCapacity;
            resourceDesc.Height = 1;
            resourceDesc.DepthOrArraySize = 1;
            resourceDesc.MipLevels = 1;
            resourceDesc.Format = DXGI_FORMAT_UNKNOWN;
            resourceDesc.SampleDesc.Count = 1;
            resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            resourceDesc.Flags = flags;
            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProperties,
                    D3D12_HEAP_FLAG_NONE,
                    &resourceDesc,
                    initialState,
                    nullptr,
                    IID_PPV_ARGS(&resource)),
                description);
            capacityBytes = newCapacity;
            return true;
        }

        bool EnsureGpuFrustumCullReadbackBufferCapacity(
            UINT requiredBytes,
            UINT allocationAlignmentBytes)
        {
            requiredBytes = std::max(1u, requiredBytes);
            allocationAlignmentBytes = std::max(1u, allocationAlignmentBytes);
            if (requiredBytes <= sceneGeometryIndirectCommandReadbackCapacity_
                && sceneGeometryIndirectCommandReadbackBuffer_ != nullptr
                && sceneGeometryIndirectCommandReadbackMapped_ != nullptr)
            {
                return false;
            }

            const UINT doubledCapacity = sceneGeometryIndirectCommandReadbackCapacity_ == 0
                ? 256u
                : (sceneGeometryIndirectCommandReadbackCapacity_ > std::numeric_limits<UINT>::max() / 2u
                    ? std::numeric_limits<UINT>::max()
                    : sceneGeometryIndirectCommandReadbackCapacity_ * 2u);
            const UINT newCapacity = AlignCapacity(
                std::max(requiredBytes, doubledCapacity),
                allocationAlignmentBytes,
                "GPU indirect-command readback capacity alignment overflow.");
            if (newCapacity < requiredBytes)
            {
                throw std::overflow_error("GPU indirect-command readback capacity overflow.");
            }

            if (sceneGeometryIndirectCommandReadbackBuffer_ != nullptr)
            {
                frameUploadGarbage_[frameIndex_].push_back(sceneGeometryIndirectCommandReadbackBuffer_);
                sceneGeometryIndirectCommandReadbackMapped_ = nullptr;
                sceneGeometryIndirectCommandReadbackBuffer_.Reset();
            }

            D3D12_HEAP_PROPERTIES heapProperties{};
            heapProperties.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC resourceDesc{};
            resourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            resourceDesc.Width = newCapacity;
            resourceDesc.Height = 1;
            resourceDesc.DepthOrArraySize = 1;
            resourceDesc.MipLevels = 1;
            resourceDesc.Format = DXGI_FORMAT_UNKNOWN;
            resourceDesc.SampleDesc.Count = 1;
            resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            resourceDesc.Flags = D3D12_RESOURCE_FLAG_NONE;
            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProperties,
                    D3D12_HEAP_FLAG_NONE,
                    &resourceDesc,
                    D3D12_RESOURCE_STATE_COPY_DEST,
                    nullptr,
                    IID_PPV_ARGS(&sceneGeometryIndirectCommandReadbackBuffer_)),
                "Failed to create GPU indirect-command readback buffer.");

            ThrowIfFailed(
                sceneGeometryIndirectCommandReadbackBuffer_->Map(
                    0,
                    nullptr,
                    reinterpret_cast<void**>(&sceneGeometryIndirectCommandReadbackMapped_)),
                "Failed to map GPU indirect-command readback buffer.");
            sceneGeometryIndirectCommandReadbackCapacity_ = newCapacity;
            return true;
        }

        GeometryCullingInstanceData MakeGeometryCullingInstanceData(
            const GpuSubmesh* submesh,
            UINT batchIndex,
            UINT outputFirstInstance) const
        {
            GeometryCullingInstanceData result{};
            result.batchIndex = batchIndex;
            result.outputFirstInstance = outputFirstInstance;

            const Bounds3f* bounds = submesh != nullptr ? &submesh->localBounds : nullptr;
            const bool validBounds = bounds != nullptr
                && bounds->valid
                && std::isfinite(bounds->min.x)
                && std::isfinite(bounds->min.y)
                && std::isfinite(bounds->min.z)
                && std::isfinite(bounds->max.x)
                && std::isfinite(bounds->max.y)
                && std::isfinite(bounds->max.z);
            if (!validBounds)
            {
                result.localCenter[0] = 0.0f;
                result.localCenter[1] = 0.0f;
                result.localCenter[2] = 0.0f;
                result.localHalfExtent[0] = 1.0e10f;
                result.localHalfExtent[1] = 1.0e10f;
                result.localHalfExtent[2] = 1.0e10f;
                return result;
            }

            const Vec3f center
            {
                (bounds->min.x + bounds->max.x) * 0.5f,
                (bounds->min.y + bounds->max.y) * 0.5f,
                (bounds->min.z + bounds->max.z) * 0.5f
            };
            const Vec3f halfExtent
            {
                std::max(std::fabs(bounds->max.x - bounds->min.x) * 0.5f, 0.001f),
                std::max(std::fabs(bounds->max.y - bounds->min.y) * 0.5f, 0.001f),
                std::max(std::fabs(bounds->max.z - bounds->min.z) * 0.5f, 0.001f)
            };
            if (!std::isfinite(center.x)
                || !std::isfinite(center.y)
                || !std::isfinite(center.z)
                || !std::isfinite(halfExtent.x)
                || !std::isfinite(halfExtent.y)
                || !std::isfinite(halfExtent.z))
            {
                result.localCenter[0] = 0.0f;
                result.localCenter[1] = 0.0f;
                result.localCenter[2] = 0.0f;
                result.localHalfExtent[0] = 1.0e10f;
                result.localHalfExtent[1] = 1.0e10f;
                result.localHalfExtent[2] = 1.0e10f;
                return result;
            }

            result.localCenter[0] = center.x;
            result.localCenter[1] = center.y;
            result.localCenter[2] = center.z;
            result.localHalfExtent[0] = halfExtent.x;
            result.localHalfExtent[1] = halfExtent.y;
            result.localHalfExtent[2] = halfExtent.z;
            return result;
        }

        FrustumCullConstants BuildFrustumCullConstants(
            const Mat4f& viewProj,
            const Vec3f& cameraPosition,
            UINT hiZWidth,
            UINT hiZHeight,
            UINT hiZMaxMip,
            bool occlusionEnabled,
            bool resetOcclusionHistory,
            UINT instanceCount,
            UINT batchCount) const
        {
            FrustumCullConstants constants{};
            constants.instanceCount = instanceCount;
            constants.batchCount = batchCount;
            constants.enabled = 1;
            constants.occlusionEnabled = occlusionEnabled ? 1u : 0u;
            constants.resetOcclusionHistory = resetOcclusionHistory ? 1u : 0u;
            ToColumnMajorMatrix(viewProj, constants.viewProj);
            constants.cameraPosition[0] = cameraPosition.x;
            constants.cameraPosition[1] = cameraPosition.y;
            constants.cameraPosition[2] = cameraPosition.z;
            constants.cameraPosition[3] = 1.0f;
            constants.hiZSize[0] = static_cast<float>(hiZWidth);
            constants.hiZSize[1] = static_cast<float>(hiZHeight);
            constants.hiZSize[2] = hiZWidth > 0 ? 1.0f / static_cast<float>(hiZWidth) : 0.0f;
            constants.hiZSize[3] = hiZHeight > 0 ? 1.0f / static_cast<float>(hiZHeight) : 0.0f;
            constants.hiZMaxMip = hiZMaxMip;

            auto buildPlane = [&](UINT planeIndex, int firstRow, float firstScale, int secondRow, float secondScale)
                {
                    float raw[4]{};
                    for (UINT column = 0; column < 4; ++column)
                    {
                        raw[column] = viewProj.m[firstRow][column] * firstScale
                            + (secondRow >= 0 ? viewProj.m[secondRow][column] * secondScale : 0.0f);
                    }

                    const float length = std::sqrt(
                        raw[0] * raw[0]
                        + raw[1] * raw[1]
                        + raw[2] * raw[2]);
                    if (!std::isfinite(length) || length <= 0.000001f)
                    {
                        constants.enabled = 0;
                        return;
                    }

                    for (UINT component = 0; component < 4; ++component)
                    {
                        constants.planes[planeIndex][component] = raw[component] / length;
                    }
                };

            buildPlane(0, 3, 1.0f, 0, 1.0f);  // left
            buildPlane(1, 3, 1.0f, 0, -1.0f); // right
            buildPlane(2, 3, 1.0f, 1, 1.0f);  // bottom
            buildPlane(3, 3, 1.0f, 1, -1.0f); // top
            buildPlane(4, 2, 1.0f, -1, 0.0f); // far for reverse-Z
            buildPlane(5, 3, 1.0f, 2, -1.0f); // near for reverse-Z
            return constants;
        }

        bool PrepareGpuFrustumCulling(
            const Mat4f& viewProj,
            const Vec3f& cameraPosition,
            UINT frameUploadSlot,
            UINT geometryInstanceFrameStride,
            D3D12_GPU_VIRTUAL_ADDRESS objectBufferBaseAddress,
            UINT objectStride,
            bool occlusionEnabled,
            const std::vector<GeometryInstanceData>& geometryInstances,
            const std::vector<InstancedGeometryBatch>& geometryBatches)
        {
            gpuFrustumCullFrameReady_ = false;
            gpuFrustumCullOcclusionEnabled_ = false;
            gpuFrustumCullInstanceCount_ = 0;
            gpuFrustumCullBatchCount_ = 0;
            gpuFrustumCullVisibleInstanceFrameOffset_ = 0;
            gpuFrustumCullIndirectCommandFrameOffset_ = 0;
            gpuFrustumCullIndirectCommandUploadFrameOffset_ = 0;
            gpuFrustumCullVisibleInstanceFrameStride_ = 0;
            gpuFrustumCullIndirectCommandFrameStride_ = 0;
            gpuFrustumCullVisibleInstanceFrameAddress_ = 0;
            gpuFrustumCullConstantAddress_ = 0;
            gpuFrustumCullIndirectCommandReadbackFrameOffset_ = 0;
            gpuFrustumCullIndirectCommandReadbackFrameStride_ = 0;
            gpuFrustumCullSrvTableGpu_ = {};
            gpuFrustumCullUavTableGpu_ = {};

            if (!gpuFrustumCullingEnabled_
                || sceneFrustumCullPso_ == nullptr
                || sceneGeometryIndirectCommandSignature_ == nullptr
                || sceneFrustumCullDescriptorsAllocated_ == false
                || frameUploadSlot >= kSceneRenderSlotCount
                || geometryInstances.empty()
                || geometryBatches.empty()
                || geometryCullingInstances_.size() != geometryInstances.size())
            {
                return false;
            }

            const UINT instanceCount = CheckedSizeToUInt(geometryInstances.size(), "GPU frustum-culling instance count overflow.");
            const UINT batchCount = CheckedSizeToUInt(geometryBatches.size(), "GPU frustum-culling batch count overflow.");
            const UINT instanceStride = static_cast<UINT>(sizeof(GeometryInstanceData));
            const UINT cullingDataStride = static_cast<UINT>(sizeof(GeometryCullingInstanceData));
            const UINT indirectCommandStride = static_cast<UINT>(sizeof(GpuIndirectGeometryCommand));
            const UINT cullingDataFrameBytes = CheckedUIntProduct(
                std::max(1u, instanceCount),
                cullingDataStride,
                "GPU frustum-culling metadata frame size overflow.");
            const UINT visibleInstanceFrameBytes = CheckedUIntProduct(
                std::max(1u, instanceCount),
                instanceStride,
                "GPU visible instance frame size overflow.");
            const UINT indirectCommandFrameBytes = CheckedUIntProduct(
                std::max(1u, batchCount),
                indirectCommandStride,
                "GPU indirect command frame size overflow.");
            const UINT cullingConstantFrameStride = AlignConstantBufferSize(static_cast<UINT>(sizeof(FrustumCullConstants)));
            const UINT cullingConstantBytes = CheckedUIntProduct(
                cullingConstantFrameStride,
                static_cast<UINT>(kSceneRenderSlotCount),
                "GPU frustum-culling constant buffer size overflow.");
            const UINT cullingDataBytes = CheckedUIntProduct(
                cullingDataFrameBytes,
                static_cast<UINT>(kSceneRenderSlotCount),
                "GPU frustum-culling metadata buffer size overflow.");
            const UINT visibleInstanceBytes = CheckedUIntProduct(
                visibleInstanceFrameBytes,
                static_cast<UINT>(kSceneRenderSlotCount),
                "GPU visible instance buffer size overflow.");
            const UINT indirectCommandBytes = CheckedUIntProduct(
                indirectCommandFrameBytes,
                static_cast<UINT>(kSceneRenderSlotCount),
                "GPU indirect command buffer size overflow.");
            const UINT indirectCommandReadbackBytes = indirectCommandBytes;
            const UINT occlusionHistoryFrameBytes = CheckedUIntProduct(
                std::max(1u, instanceCount),
                static_cast<UINT>(sizeof(UINT)),
                "GPU occlusion-history frame size overflow.");
            const UINT occlusionHistoryBytes = CheckedUIntProduct(
                occlusionHistoryFrameBytes,
                static_cast<UINT>(kSceneRenderCallsPerFrame),
                "GPU occlusion-history buffer size overflow.");

            const bool cullingDataBufferGrew = EnsureUploadBufferCapacity(
                sceneGeometryCullingDataBuffer_,
                sceneGeometryCullingDataBufferMapped_,
                sceneGeometryCullingDataBufferCapacity_,
                cullingDataBytes,
                cullingDataFrameBytes);
            const bool visibleInstanceBufferGrew = EnsureGpuFrustumCullDefaultBufferCapacity(
                sceneGeometryVisibleInstanceBuffer_,
                sceneGeometryVisibleInstanceBufferCapacity_,
                visibleInstanceBytes,
                visibleInstanceFrameBytes,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_COMMON,
                "Failed to create GPU visible-instance buffer.");
            const bool commandBufferGrew = EnsureGpuFrustumCullDefaultBufferCapacity(
                sceneGeometryIndirectCommandBuffer_,
                sceneGeometryIndirectCommandBufferCapacity_,
                indirectCommandBytes,
                indirectCommandFrameBytes,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_COPY_DEST,
                "Failed to create GPU indirect-command buffer.");
            const bool occlusionHistoryBufferGrew = EnsureGpuFrustumCullDefaultBufferCapacity(
                sceneOcclusionHistoryBuffer_,
                sceneOcclusionHistoryBufferCapacity_,
                occlusionHistoryBytes,
                occlusionHistoryBytes,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_COMMON,
                "Failed to create GPU occlusion-history buffer.");
            EnsureUploadBufferCapacity(
                sceneGeometryIndirectCommandUploadBuffer_,
                sceneGeometryIndirectCommandUploadMapped_,
                sceneGeometryIndirectCommandUploadCapacity_,
                indirectCommandBytes,
                indirectCommandFrameBytes);
            const bool commandReadbackBufferGrew = EnsureGpuFrustumCullReadbackBufferCapacity(
                indirectCommandReadbackBytes,
                indirectCommandFrameBytes);
            EnsureConstantBufferCapacity(
                sceneFrustumCullConstantBuffer_,
                sceneFrustumCullConstantBufferMapped_,
                sceneFrustumCullConstantBufferCapacity_,
                cullingConstantBytes,
                cullingConstantBytes);

            if (cullingDataBufferGrew)
            {
                std::fill(
                    uploadedGeometryCullingDataVersions_.begin(),
                    uploadedGeometryCullingDataVersions_.end(),
                    0u);
            }
            if (visibleInstanceBufferGrew)
            {
                sceneGeometryVisibleInstanceState_ = D3D12_RESOURCE_STATE_COMMON;
            }
            if (commandBufferGrew)
            {
                sceneGeometryIndirectCommandState_ = D3D12_RESOURCE_STATE_COPY_DEST;
            }
            if (occlusionHistoryBufferGrew)
            {
                sceneOcclusionHistoryState_ = D3D12_RESOURCE_STATE_COMMON;
                sceneOcclusionHistoryVersions_.fill(0u);
            }
            if (commandReadbackBufferGrew)
            {
                gpuFrustumCullReadbackBatchCounts_.fill(0u);
                gpuFrustumCullReadbackSourceInstanceCounts_.fill(0u);
                gpuFrustumCullReadbackFrameStrides_.fill(0u);
                gpuFrustumCullLastReadbackValid_ = false;
            }

            const UINT cullingDataFrameStride =
                (sceneGeometryCullingDataBufferCapacity_ / static_cast<UINT>(kSceneRenderSlotCount) / cullingDataStride)
                * cullingDataStride;
            const UINT visibleInstanceFrameStride =
                (sceneGeometryVisibleInstanceBufferCapacity_ / static_cast<UINT>(kSceneRenderSlotCount) / instanceStride)
                * instanceStride;
            const UINT indirectCommandFrameStride =
                (sceneGeometryIndirectCommandBufferCapacity_ / static_cast<UINT>(kSceneRenderSlotCount) / indirectCommandStride)
                * indirectCommandStride;
            const UINT indirectCommandUploadFrameStride =
                (sceneGeometryIndirectCommandUploadCapacity_ / static_cast<UINT>(kSceneRenderSlotCount) / indirectCommandStride)
                * indirectCommandStride;
            const UINT indirectCommandReadbackFrameStride =
                (sceneGeometryIndirectCommandReadbackCapacity_ / static_cast<UINT>(kSceneRenderSlotCount) / indirectCommandStride)
                * indirectCommandStride;
            const UINT occlusionHistoryFrameStride =
                (sceneOcclusionHistoryBufferCapacity_ / static_cast<UINT>(kSceneRenderCallsPerFrame) / static_cast<UINT>(sizeof(UINT)))
                * static_cast<UINT>(sizeof(UINT));
            const UINT cullingConstantStride =
                (sceneFrustumCullConstantBufferCapacity_ / static_cast<UINT>(kSceneRenderSlotCount) / cullingConstantFrameStride)
                * cullingConstantFrameStride;
            if (cullingDataFrameStride < cullingDataFrameBytes
                || visibleInstanceFrameStride < visibleInstanceFrameBytes
                || indirectCommandFrameStride < indirectCommandFrameBytes
                || indirectCommandUploadFrameStride < indirectCommandFrameBytes
                || indirectCommandReadbackFrameStride < indirectCommandFrameBytes
                || occlusionHistoryFrameStride < occlusionHistoryFrameBytes
                || cullingConstantStride < cullingConstantFrameStride)
            {
                throw std::runtime_error("GPU frustum-culling frame slice is smaller than its requested payload.");
            }

            const UINT64 cullingDataFrameOffset = static_cast<UINT64>(frameUploadSlot) * cullingDataFrameStride;
            const UINT64 visibleInstanceFrameOffset = static_cast<UINT64>(frameUploadSlot) * visibleInstanceFrameStride;
            const UINT64 indirectCommandFrameOffset = static_cast<UINT64>(frameUploadSlot) * indirectCommandFrameStride;
            const UINT64 indirectCommandUploadFrameOffset = static_cast<UINT64>(frameUploadSlot) * indirectCommandUploadFrameStride;
            const UINT64 indirectCommandReadbackFrameOffset = static_cast<UINT64>(frameUploadSlot) * indirectCommandReadbackFrameStride;
            const UINT historySlice = frameUploadSlot % kSceneRenderCallsPerFrame;
            const UINT64 occlusionHistoryFrameOffset = static_cast<UINT64>(historySlice) * occlusionHistoryFrameStride;
            const UINT64 cullingConstantFrameOffset = static_cast<UINT64>(frameUploadSlot) * cullingConstantStride;

            if (uploadedGeometryCullingDataVersions_[frameUploadSlot] != geometryCullingDataVersion_)
            {
                std::memcpy(
                    sceneGeometryCullingDataBufferMapped_ + cullingDataFrameOffset,
                    geometryCullingInstances_.data(),
                    static_cast<std::size_t>(instanceCount) * sizeof(GeometryCullingInstanceData));
                uploadedGeometryCullingDataVersions_[frameUploadSlot] = geometryCullingDataVersion_;
            }

            // Occlusion is evaluated against the current frame's Hi-Z pyramid,
            // which is built by the depth-prepass/Hi-Z passes immediately before
            // this compute pass.
            const bool activeOcclusion = occlusionEnabled
                && sceneHiZTexture_ != nullptr
                && sceneHiZMipLevels_ > 0;
            const bool resetOcclusionHistory =
                sceneOcclusionHistoryVersions_[historySlice] != geometryCullingDataVersion_;
            if (resetOcclusionHistory)
            {
                sceneOcclusionHistoryVersions_[historySlice] = geometryCullingDataVersion_;
            }
            const FrustumCullConstants cullingConstants = BuildFrustumCullConstants(
                viewProj,
                cameraPosition,
                sceneHiZWidth_,
                sceneHiZHeight_,
                sceneHiZMipLevels_ > 0 ? sceneHiZMipLevels_ - 1 : 0,
                activeOcclusion,
                resetOcclusionHistory,
                instanceCount,
                batchCount);
            std::memcpy(
                sceneFrustumCullConstantBufferMapped_ + cullingConstantFrameOffset,
                &cullingConstants,
                sizeof(cullingConstants));

            auto* indirectCommands = reinterpret_cast<GpuIndirectGeometryCommand*>(
                sceneGeometryIndirectCommandUploadMapped_ + indirectCommandUploadFrameOffset);
            for (UINT batchIndex = 0; batchIndex < batchCount; ++batchIndex)
            {
                const InstancedGeometryBatch& batch = geometryBatches[batchIndex];
                GpuIndirectGeometryCommand& command = indirectCommands[batchIndex];
                command = {};
                command.objectConstantsAddress = objectBufferBaseAddress
                    + static_cast<UINT64>(batchIndex) * static_cast<UINT64>(objectStride);
                command.draw.IndexCountPerInstance = batch.submesh != nullptr ? batch.submesh->indexCount : 0;
                command.draw.InstanceCount = 0;
                command.draw.StartIndexLocation = 0;
                command.draw.BaseVertexLocation = 0;
                command.draw.StartInstanceLocation = batch.firstInstance;
            }

            D3D12_SHADER_RESOURCE_VIEW_DESC instanceSrvDesc{};
            instanceSrvDesc.Format = DXGI_FORMAT_UNKNOWN;
            instanceSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
            instanceSrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            instanceSrvDesc.Buffer.FirstElement =
                (static_cast<UINT64>(frameUploadSlot) * static_cast<UINT64>(geometryInstanceFrameStride))
                / static_cast<UINT64>(instanceStride);
            instanceSrvDesc.Buffer.NumElements = instanceCount;
            instanceSrvDesc.Buffer.StructureByteStride = instanceStride;
            instanceSrvDesc.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_NONE;
            device_->CreateShaderResourceView(
                sceneGeometryInstanceBuffer_.Get(),
                &instanceSrvDesc,
                OffsetSceneDescriptor(
                    sceneFrustumCullSrvRangeCpu_,
                    sceneSrvDescriptorSize_,
                    frameUploadSlot * kGpuFrustumCullSrvDescriptorsPerFrame));

            D3D12_SHADER_RESOURCE_VIEW_DESC cullingDataSrvDesc{};
            cullingDataSrvDesc.Format = DXGI_FORMAT_UNKNOWN;
            cullingDataSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
            cullingDataSrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            cullingDataSrvDesc.Buffer.FirstElement = cullingDataFrameOffset / cullingDataStride;
            cullingDataSrvDesc.Buffer.NumElements = instanceCount;
            cullingDataSrvDesc.Buffer.StructureByteStride = cullingDataStride;
            cullingDataSrvDesc.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_NONE;
            device_->CreateShaderResourceView(
                sceneGeometryCullingDataBuffer_.Get(),
                &cullingDataSrvDesc,
                OffsetSceneDescriptor(
                    sceneFrustumCullSrvRangeCpu_,
                    sceneSrvDescriptorSize_,
                    frameUploadSlot * kGpuFrustumCullSrvDescriptorsPerFrame + 1));

            const UINT frameSrvDescriptorOffset = frameUploadSlot * kGpuFrustumCullSrvDescriptorsPerFrame;
            if (sceneHiZDescriptorsAllocated_ && sceneHiZTexture_ != nullptr)
            {
                device_->CopyDescriptorsSimple(
                    1,
                    OffsetSceneDescriptor(sceneFrustumCullSrvRangeCpu_, sceneSrvDescriptorSize_, frameSrvDescriptorOffset + 2),
                    sceneHiZSrvRangeCpu_,
                    D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            }
            else
            {
                device_->CopyDescriptorsSimple(
                    1,
                    OffsetSceneDescriptor(sceneFrustumCullSrvRangeCpu_, sceneSrvDescriptorSize_, frameSrvDescriptorOffset + 2),
                    sceneDepthSrvCpu_,
                    D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            }

            D3D12_UNORDERED_ACCESS_VIEW_DESC visibleInstanceUavDesc{};
            visibleInstanceUavDesc.Format = DXGI_FORMAT_UNKNOWN;
            visibleInstanceUavDesc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            visibleInstanceUavDesc.Buffer.FirstElement = visibleInstanceFrameOffset / instanceStride;
            visibleInstanceUavDesc.Buffer.NumElements = visibleInstanceFrameStride / instanceStride;
            visibleInstanceUavDesc.Buffer.StructureByteStride = instanceStride;
            visibleInstanceUavDesc.Buffer.CounterOffsetInBytes = 0;
            visibleInstanceUavDesc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_NONE;
            device_->CreateUnorderedAccessView(
                sceneGeometryVisibleInstanceBuffer_.Get(),
                nullptr,
                &visibleInstanceUavDesc,
                OffsetSceneDescriptor(
                    sceneFrustumCullUavRangeCpu_,
                    sceneSrvDescriptorSize_,
                    frameUploadSlot * kGpuFrustumCullUavDescriptorsPerFrame));

            D3D12_UNORDERED_ACCESS_VIEW_DESC indirectCommandUavDesc{};
            indirectCommandUavDesc.Format = DXGI_FORMAT_R32_TYPELESS;
            indirectCommandUavDesc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            indirectCommandUavDesc.Buffer.FirstElement = indirectCommandFrameOffset / sizeof(UINT);
            indirectCommandUavDesc.Buffer.NumElements = indirectCommandFrameStride / sizeof(UINT);
            indirectCommandUavDesc.Buffer.StructureByteStride = 0;
            indirectCommandUavDesc.Buffer.CounterOffsetInBytes = 0;
            indirectCommandUavDesc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
            device_->CreateUnorderedAccessView(
                sceneGeometryIndirectCommandBuffer_.Get(),
                nullptr,
                &indirectCommandUavDesc,
                OffsetSceneDescriptor(
                    sceneFrustumCullUavRangeCpu_,
                    sceneSrvDescriptorSize_,
                    frameUploadSlot * kGpuFrustumCullUavDescriptorsPerFrame + 1));

            D3D12_UNORDERED_ACCESS_VIEW_DESC occlusionHistoryUavDesc{};
            occlusionHistoryUavDesc.Format = DXGI_FORMAT_R32_TYPELESS;
            occlusionHistoryUavDesc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            occlusionHistoryUavDesc.Buffer.FirstElement = occlusionHistoryFrameOffset / sizeof(UINT);
            occlusionHistoryUavDesc.Buffer.NumElements = occlusionHistoryFrameStride / sizeof(UINT);
            occlusionHistoryUavDesc.Buffer.StructureByteStride = 0;
            occlusionHistoryUavDesc.Buffer.CounterOffsetInBytes = 0;
            occlusionHistoryUavDesc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
            const D3D12_CPU_DESCRIPTOR_HANDLE occlusionHistoryUavCpu = OffsetSceneDescriptor(
                sceneFrustumCullUavRangeCpu_,
                sceneSrvDescriptorSize_,
                frameUploadSlot * kGpuFrustumCullUavDescriptorsPerFrame + 2);
            device_->CreateUnorderedAccessView(
                sceneOcclusionHistoryBuffer_.Get(),
                nullptr,
                &occlusionHistoryUavDesc,
                occlusionHistoryUavCpu);

            gpuFrustumCullFrameReady_ = true;
            gpuFrustumCullOcclusionEnabled_ = activeOcclusion;
            gpuFrustumCullInstanceCount_ = instanceCount;
            gpuFrustumCullBatchCount_ = batchCount;
            gpuFrustumCullVisibleInstanceFrameOffset_ = visibleInstanceFrameOffset;
            gpuFrustumCullIndirectCommandFrameOffset_ = indirectCommandFrameOffset;
            gpuFrustumCullIndirectCommandUploadFrameOffset_ = indirectCommandUploadFrameOffset;
            gpuFrustumCullVisibleInstanceFrameStride_ = visibleInstanceFrameStride;
            gpuFrustumCullIndirectCommandFrameStride_ = indirectCommandFrameStride;
            gpuFrustumCullIndirectCommandReadbackFrameOffset_ = indirectCommandReadbackFrameOffset;
            gpuFrustumCullIndirectCommandReadbackFrameStride_ = indirectCommandReadbackFrameStride;
            gpuFrustumCullVisibleInstanceFrameAddress_ = sceneGeometryVisibleInstanceBuffer_->GetGPUVirtualAddress()
                + visibleInstanceFrameOffset;
            gpuFrustumCullConstantAddress_ = sceneFrustumCullConstantBuffer_->GetGPUVirtualAddress()
                + cullingConstantFrameOffset;
            gpuFrustumCullSrvTableGpu_ = OffsetSceneDescriptor(
                sceneFrustumCullSrvRangeGpu_,
                sceneSrvDescriptorSize_,
                frameSrvDescriptorOffset);
            gpuFrustumCullUavTableGpu_ = OffsetSceneDescriptor(
                sceneFrustumCullUavRangeGpu_,
                sceneSrvDescriptorSize_,
                frameUploadSlot * kGpuFrustumCullUavDescriptorsPerFrame);
            gpuFrustumCullReadbackBatchCounts_[frameUploadSlot] = batchCount;
            gpuFrustumCullReadbackSourceInstanceCounts_[frameUploadSlot] = instanceCount;
            gpuFrustumCullReadbackFrameStrides_[frameUploadSlot] = indirectCommandReadbackFrameStride;
            if (frameIndex_ < kFrameCount
                && (frameUploadSlot % kSceneRenderCallsPerFrame) == 0)
            {
                GpuFrustumCullMainReadbackFrame& mainReadback = gpuFrustumCullMainReadbackFrames_[frameIndex_];
                mainReadback.buffer = sceneGeometryIndirectCommandReadbackBuffer_;
                mainReadback.mapped = sceneGeometryIndirectCommandReadbackMapped_;
                mainReadback.batchCount = batchCount;
                mainReadback.sourceInstanceCount = instanceCount;
                mainReadback.frameStride = indirectCommandReadbackFrameStride;
                mainReadback.valid = true;
            }
            return true;
        }

        void ReadGpuFrustumCullingResults()
        {
            gpuFrustumCullLastReadbackValid_ = false;
            gpuFrustumCullVisibleInstancesLastFrame_ = 0;
            gpuFrustumCullSourceInstancesLastFrame_ = 0;
            const UINT readbackSlot = frameIndex_ * kSceneRenderCallsPerFrame;
            if (frameIndex_ >= kFrameCount || readbackSlot >= kSceneRenderSlotCount)
            {
                return;
            }

            GpuFrustumCullMainReadbackFrame& readbackFrame = gpuFrustumCullMainReadbackFrames_[frameIndex_];
            if (!readbackFrame.valid
                || readbackFrame.buffer == nullptr
                || readbackFrame.mapped == nullptr
                || readbackFrame.batchCount == 0
                || readbackFrame.sourceInstanceCount == 0
                || readbackFrame.frameStride < sizeof(GpuIndirectGeometryCommand))
            {
                readbackFrame = {};
                return;
            }

            const auto* commands = reinterpret_cast<const GpuIndirectGeometryCommand*>(
                readbackFrame.mapped
                + static_cast<UINT64>(readbackSlot) * static_cast<UINT64>(readbackFrame.frameStride));
            std::uint64_t visibleInstanceCount = 0;
            for (UINT batchIndex = 0; batchIndex < readbackFrame.batchCount; ++batchIndex)
            {
                visibleInstanceCount += commands[batchIndex].draw.InstanceCount;
            }

            gpuFrustumCullVisibleInstancesLastFrame_ = static_cast<UINT>(std::min<std::uint64_t>(
                std::min<std::uint64_t>(visibleInstanceCount, readbackFrame.sourceInstanceCount),
                std::numeric_limits<UINT>::max()));
            gpuFrustumCullSourceInstancesLastFrame_ = readbackFrame.sourceInstanceCount;
            gpuFrustumCullLastReadbackValid_ = true;
            readbackFrame = {};
        }

        void RecordGpuFrustumCulling()
        {
            if (!gpuFrustumCullFrameReady_)
            {
                return;
            }

            GpuTimingScope cullingScope(*this, "GPU Frustum Culling");
            if (sceneGeometryIndirectCommandState_ != D3D12_RESOURCE_STATE_COPY_DEST)
            {
                const D3D12_RESOURCE_BARRIER barrier = TransitionBarrier(
                    sceneGeometryIndirectCommandBuffer_.Get(),
                    sceneGeometryIndirectCommandState_,
                    D3D12_RESOURCE_STATE_COPY_DEST);
                commandList_->ResourceBarrier(1, &barrier);
                sceneGeometryIndirectCommandState_ = D3D12_RESOURCE_STATE_COPY_DEST;
            }

            const UINT commandBytes = CheckedUIntProduct(
                gpuFrustumCullBatchCount_,
                static_cast<UINT>(sizeof(GpuIndirectGeometryCommand)),
                "GPU indirect command copy size overflow.");
            commandList_->CopyBufferRegion(
                sceneGeometryIndirectCommandBuffer_.Get(),
                gpuFrustumCullIndirectCommandFrameOffset_,
                sceneGeometryIndirectCommandUploadBuffer_.Get(),
                gpuFrustumCullIndirectCommandUploadFrameOffset_,
                commandBytes);

            std::array<D3D12_RESOURCE_BARRIER, 3> computeBarriers{};
            UINT computeBarrierCount = 0;
            if (sceneGeometryVisibleInstanceState_ != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
            {
                computeBarriers[computeBarrierCount++] = TransitionBarrier(
                    sceneGeometryVisibleInstanceBuffer_.Get(),
                    sceneGeometryVisibleInstanceState_,
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                sceneGeometryVisibleInstanceState_ = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            }
            if (sceneGeometryIndirectCommandState_ != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
            {
                computeBarriers[computeBarrierCount++] = TransitionBarrier(
                    sceneGeometryIndirectCommandBuffer_.Get(),
                    sceneGeometryIndirectCommandState_,
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                sceneGeometryIndirectCommandState_ = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            }
            if (sceneOcclusionHistoryState_ != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
            {
                computeBarriers[computeBarrierCount++] = TransitionBarrier(
                    sceneOcclusionHistoryBuffer_.Get(),
                    sceneOcclusionHistoryState_,
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                sceneOcclusionHistoryState_ = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            }
            else
            {
                // The history buffer is shared by scene views and frames. A
                // UAV barrier makes the previous dispatch visible before this
                // dispatch reads the hysteresis bit.
                computeBarriers[computeBarrierCount++] = UavBarrier(sceneOcclusionHistoryBuffer_.Get());
            }
            if (computeBarrierCount > 0)
            {
                commandList_->ResourceBarrier(computeBarrierCount, computeBarriers.data());
            }

            SetTrackedDescriptorHeap(sceneSrvHeap_.Get());
            commandList_->SetComputeRootSignature(sceneFrustumCullRootSignature_.Get());
            commandList_->SetPipelineState(sceneFrustumCullPso_.Get());
            commandList_->SetComputeRootConstantBufferView(0, gpuFrustumCullConstantAddress_);
            commandList_->SetComputeRootDescriptorTable(1, gpuFrustumCullSrvTableGpu_);
            commandList_->SetComputeRootDescriptorTable(2, gpuFrustumCullUavTableGpu_);

            const UINT groupCount = (gpuFrustumCullInstanceCount_ + 63u) / 64u;
            commandList_->Dispatch(groupCount, 1, 1);

            std::array<D3D12_RESOURCE_BARRIER, 4> completionBarriers{};
            UINT completionBarrierCount = 0;
            completionBarriers[completionBarrierCount++] = UavBarrier(sceneGeometryVisibleInstanceBuffer_.Get());
            completionBarriers[completionBarrierCount++] = UavBarrier(sceneGeometryIndirectCommandBuffer_.Get());
            completionBarriers[completionBarrierCount++] = TransitionBarrier(
                sceneGeometryVisibleInstanceBuffer_.Get(),
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
            completionBarriers[completionBarrierCount++] = TransitionBarrier(
                sceneGeometryIndirectCommandBuffer_.Get(),
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_COPY_SOURCE);
            commandList_->ResourceBarrier(completionBarrierCount, completionBarriers.data());
            sceneGeometryVisibleInstanceState_ = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
            sceneGeometryIndirectCommandState_ = D3D12_RESOURCE_STATE_COPY_SOURCE;

            commandList_->CopyBufferRegion(
                sceneGeometryIndirectCommandReadbackBuffer_.Get(),
                gpuFrustumCullIndirectCommandReadbackFrameOffset_,
                sceneGeometryIndirectCommandBuffer_.Get(),
                gpuFrustumCullIndirectCommandFrameOffset_,
                commandBytes);

            const D3D12_RESOURCE_BARRIER indirectArgumentBarrier = TransitionBarrier(
                sceneGeometryIndirectCommandBuffer_.Get(),
                D3D12_RESOURCE_STATE_COPY_SOURCE,
                D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
            commandList_->ResourceBarrier(1, &indirectArgumentBarrier);
            sceneGeometryIndirectCommandState_ = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
        }

        void ShutdownGpuFrustumCulling()
        {
            if (sceneFrustumCullDescriptorsAllocated_)
            {
                sceneDescriptorAllocator_.FreeRange(
                    sceneFrustumCullSrvRangeCpu_,
                    kGpuFrustumCullSrvDescriptorsPerFrame * static_cast<UINT>(kSceneRenderSlotCount));
                sceneDescriptorAllocator_.FreeRange(
                    sceneFrustumCullUavRangeCpu_,
                    kGpuFrustumCullUavDescriptorsPerFrame * static_cast<UINT>(kSceneRenderSlotCount));
            }
            sceneFrustumCullSrvRangeCpu_ = {};
            sceneFrustumCullSrvRangeGpu_ = {};
            sceneFrustumCullUavRangeCpu_ = {};
            sceneFrustumCullUavRangeGpu_ = {};
            sceneFrustumCullDescriptorsAllocated_ = false;

            if (sceneHiZDescriptorsAllocated_)
            {
                sceneDescriptorAllocator_.FreeRange(
                    sceneHiZSrvRangeCpu_,
                    1 + kMaxHiZMipLevels);
                sceneDescriptorAllocator_.FreeRange(
                    sceneHiZUavRangeCpu_,
                    kMaxHiZMipLevels);
                sceneHiZDescriptorsAllocated_ = false;
            }
            sceneHiZSrvRangeCpu_ = {};
            sceneHiZSrvRangeGpu_ = {};
            sceneHiZUavRangeCpu_ = {};
            sceneHiZUavRangeGpu_ = {};

            sceneFrustumCullPso_.Reset();
            sceneFrustumCullRootSignature_.Reset();
            sceneHiZPso_.Reset();
            sceneHiZRootSignature_.Reset();
            sceneHiZShader_.Reset();
            sceneHiZTexture_.Reset();
            sceneHiZWidth_ = 0;
            sceneHiZHeight_ = 0;
            sceneHiZMipLevels_ = 0;

            sceneGeometryIndirectCommandSignature_.Reset();
            sceneFrustumCullShader_.Reset();
            sceneGeometryCullingDataBuffer_.Reset();
            sceneGeometryVisibleInstanceBuffer_.Reset();
            sceneGeometryIndirectCommandBuffer_.Reset();
            sceneOcclusionHistoryBuffer_.Reset();
            sceneGeometryIndirectCommandUploadBuffer_.Reset();
            if (sceneGeometryIndirectCommandReadbackBuffer_ != nullptr
                && sceneGeometryIndirectCommandReadbackMapped_ != nullptr)
            {
                sceneGeometryIndirectCommandReadbackBuffer_->Unmap(0, nullptr);
            }
            sceneGeometryIndirectCommandReadbackBuffer_.Reset();
            sceneFrustumCullConstantBuffer_.Reset();
            sceneGeometryCullingDataBufferMapped_ = nullptr;
            sceneGeometryIndirectCommandUploadMapped_ = nullptr;
            sceneGeometryIndirectCommandReadbackMapped_ = nullptr;
            sceneFrustumCullConstantBufferMapped_ = nullptr;
            sceneGeometryCullingDataBufferCapacity_ = 0;
            sceneGeometryVisibleInstanceBufferCapacity_ = 0;
            sceneGeometryIndirectCommandBufferCapacity_ = 0;
            sceneOcclusionHistoryBufferCapacity_ = 0;
            sceneGeometryIndirectCommandUploadCapacity_ = 0;
            sceneGeometryIndirectCommandReadbackCapacity_ = 0;
            sceneFrustumCullConstantBufferCapacity_ = 0;
            sceneGeometryVisibleInstanceState_ = D3D12_RESOURCE_STATE_COMMON;
            sceneGeometryIndirectCommandState_ = D3D12_RESOURCE_STATE_COPY_DEST;
            sceneOcclusionHistoryState_ = D3D12_RESOURCE_STATE_COMMON;
            sceneOcclusionHistoryVersions_.fill(0u);
            gpuFrustumCullingEnabled_ = false;
            gpuFrustumCullFrameReady_ = false;
            gpuFrustumCullOcclusionEnabled_ = false;
            gpuFrustumCullSrvTableGpu_ = {};
            gpuFrustumCullUavTableGpu_ = {};
            gpuFrustumCullReadbackBatchCounts_.fill(0u);
            gpuFrustumCullReadbackSourceInstanceCounts_.fill(0u);
            gpuFrustumCullReadbackFrameStrides_.fill(0u);
            for (GpuFrustumCullMainReadbackFrame& readbackFrame : gpuFrustumCullMainReadbackFrames_)
            {
                readbackFrame = {};
            }
            gpuFrustumCullVisibleInstancesLastFrame_ = 0;
            gpuFrustumCullSourceInstancesLastFrame_ = 0;
            gpuFrustumCullLastReadbackValid_ = false;
        }
