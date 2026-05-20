// Stochastic screen-space reflections: trace, denoise, and composite passes.
// Included by EngineAppRendererPart2.inl inside Dx12Renderer.

        struct SssrPassConstants
        {
            float viewProj[16]{};
            float screenSize[4]{};
            float traceSize[4]{};
            float frameParams[4]{};
        };

        struct ResolvedSssrSettings
        {
            bool enabled = false;
            float iblFactor = kDefaultSssrIblFactor;
            float temporalStabilityFactor = kDefaultSssrTemporalStabilityFactor;
            float depthBufferThickness = kDefaultSssrDepthBufferThickness;
            float roughnessThreshold = kDefaultSssrRoughnessThreshold;
            float varianceThreshold = kDefaultSssrVarianceThreshold;
            int maxTraversalIntersections = kDefaultSssrMaxTraversalIntersections;
            int minTraversalOccupancy = kDefaultSssrMinTraversalOccupancy;
            int mostDetailedMip = kDefaultSssrMostDetailedMip;
            int samplesPerQuad = kDefaultSssrSamplesPerQuad;
            bool temporalVarianceGuidedTracingEnabled = kDefaultSssrTemporalVarianceGuidedTracing;
        };

        ResolvedSssrSettings ResolveSssrSettings(
            const std::vector<SceneNodeState>& sceneNodes,
            const std::vector<TransformState>& displayTransforms,
            const std::array<float, 3>& cameraPosition) const
        {
            ResolvedSssrSettings settings{};
            const Vec3f cameraPos{ cameraPosition[0], cameraPosition[1], cameraPosition[2] };

            for (std::size_t index = 0; index < sceneNodes.size(); ++index)
            {
                const SceneNodeState& node = sceneNodes[index];
                if (node.kind != SceneNodeKind::PostProcessVolume)
                {
                    continue;
                }

                const TransformState& transform = index < displayTransforms.size()
                    ? displayTransforms[index]
                    : node.transform;

                const Vec3f center{ transform.position[0], transform.position[1], transform.position[2] };
                const Vec3f extent{
                    transform.scale[0] * 0.5f,
                    transform.scale[1] * 0.5f,
                    transform.scale[2] * 0.5f
                };

                if (!node.postProcessVolume.unbound)
                {
                    const Vec3f offset = cameraPos - center;
                    if (std::abs(offset.x) > extent.x
                        || std::abs(offset.y) > extent.y
                        || std::abs(offset.z) > extent.z)
                    {
                        continue;
                    }
                }

                if (node.postProcessVolume.reflectionMethod == ReflectionMethod::Sssr)
                {
                    settings.enabled = true;
                    settings.iblFactor = node.postProcessVolume.sssrIblFactor;
                    settings.temporalStabilityFactor = node.postProcessVolume.sssrTemporalStabilityFactor;
                    settings.depthBufferThickness = node.postProcessVolume.sssrDepthBufferThickness;
                    settings.roughnessThreshold = node.postProcessVolume.sssrRoughnessThreshold;
                    settings.varianceThreshold = node.postProcessVolume.sssrVarianceThreshold;
                    settings.maxTraversalIntersections = node.postProcessVolume.sssrMaxTraversalIntersections;
                    settings.minTraversalOccupancy = node.postProcessVolume.sssrMinTraversalOccupancy;
                    settings.mostDetailedMip = node.postProcessVolume.sssrMostDetailedMip;
                    settings.samplesPerQuad = node.postProcessVolume.sssrSamplesPerQuad;
                    settings.temporalVarianceGuidedTracingEnabled = node.postProcessVolume.sssrTemporalVarianceGuidedTracing;
                }
                else if (node.postProcessVolume.reflectionMethod == ReflectionMethod::None)
                {
                    settings.enabled = false;
                }
            }

            return settings;
        }

        void EnsureSssrResources(UINT traceWidth, UINT traceHeight)
        {
            traceWidth = std::max<UINT>(traceWidth, 1u);
            traceHeight = std::max<UINT>(traceHeight, 1u);

            if (sceneSssrDenoisedTexture_ != nullptr
                && sceneSssrEnvironmentCubeTexture_ != nullptr
                && sceneSssrBrdfTexture_ != nullptr
                && sceneSssrTextureWidth_ == traceWidth
                && sceneSssrTextureHeight_ == traceHeight
                && sceneFfxSssrContextCreated_
                && sceneSssrContextWidth_ == traceWidth
                && sceneSssrContextHeight_ == traceHeight)
            {
                return;
            }

            WaitForGpu();

            if (sceneFfxSssrContextCreated_)
            {
                (void)ffxSssrContextDestroy(&sceneFfxSssrContext_);
                sceneFfxSssrContext_ = {};
                sceneFfxSssrBackendInterface_ = {};
                sceneFfxSssrScratchBuffer_.clear();
                sceneFfxSssrContextCreated_ = false;
                sceneSssrContextWidth_ = 0;
                sceneSssrContextHeight_ = 0;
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

            releaseSceneDescriptor(sceneSssrDenoisedSrvCpu_, sceneSssrDenoisedSrvGpu_);
            releaseSceneDescriptor(sceneSssrEnvironmentCubeSrvCpu_, sceneSssrEnvironmentCubeSrvGpu_);
            releaseSceneDescriptor(sceneSssrBrdfSrvCpu_, sceneSssrBrdfSrvGpu_);

            sceneSssrDenoisedTexture_.Reset();
            sceneSssrEnvironmentCubeTexture_.Reset();
            sceneSssrBrdfTexture_.Reset();
            sceneSssrTextureWidth_ = traceWidth;
            sceneSssrTextureHeight_ = traceHeight;

            D3D12_HEAP_PROPERTIES heapProps{};
            heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

            D3D12_RESOURCE_DESC traceDesc{};
            traceDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            traceDesc.Width = sceneSssrTextureWidth_;
            traceDesc.Height = sceneSssrTextureHeight_;
            traceDesc.DepthOrArraySize = 1;
            traceDesc.MipLevels = 1;
            traceDesc.Format = kSceneColorFormat;
            traceDesc.SampleDesc.Count = 1;
            traceDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            traceDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

            D3D12_CLEAR_VALUE clearValue{};
            clearValue.Format = kSceneColorFormat;
            clearValue.Color[0] = 0.0f;
            clearValue.Color[1] = 0.0f;
            clearValue.Color[2] = 0.0f;
            clearValue.Color[3] = 0.0f;

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &traceDesc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    &clearValue,
                    IID_PPV_ARGS(&sceneSssrDenoisedTexture_)),
                "Failed to create SSSR denoised texture.");

            D3D12_RESOURCE_DESC brdfDesc = traceDesc;
            brdfDesc.Width = 1;
            brdfDesc.Height = 1;
            brdfDesc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            brdfDesc.Flags = D3D12_RESOURCE_FLAG_NONE;
            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &brdfDesc,
                    D3D12_RESOURCE_STATE_COPY_DEST,
                    nullptr,
                    IID_PPV_ARGS(&sceneSssrBrdfTexture_)),
                "Failed to create SSSR BRDF texture.");

            D3D12_RESOURCE_DESC cubeDesc = brdfDesc;
            cubeDesc.DepthOrArraySize = 6;
            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &cubeDesc,
                    D3D12_RESOURCE_STATE_COPY_DEST,
                    nullptr,
                    IID_PPV_ARGS(&sceneSssrEnvironmentCubeTexture_)),
                "Failed to create SSSR environment cube texture.");

            auto initializeTextureToZero = [&](ID3D12Resource* texture, UINT subresourceCount, const char* failureMessage)
                {
                    const D3D12_RESOURCE_DESC textureDescription = texture->GetDesc();
                    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(subresourceCount);
                    std::vector<UINT> rowCounts(subresourceCount);
                    std::vector<UINT64> rowSizes(subresourceCount);
                    UINT64 uploadSize = 0;
                    device_->GetCopyableFootprints(
                        &textureDescription,
                        0,
                        subresourceCount,
                        0,
                        footprints.data(),
                        rowCounts.data(),
                        rowSizes.data(),
                        &uploadSize);

                    D3D12_HEAP_PROPERTIES uploadHeap{};
                    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

                    D3D12_RESOURCE_DESC uploadDescription{};
                    uploadDescription.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                    uploadDescription.Width = uploadSize;
                    uploadDescription.Height = 1;
                    uploadDescription.DepthOrArraySize = 1;
                    uploadDescription.MipLevels = 1;
                    uploadDescription.SampleDesc.Count = 1;
                    uploadDescription.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

                    ComPtr<ID3D12Resource> uploadResource;
                    ThrowIfFailed(
                        device_->CreateCommittedResource(
                            &uploadHeap,
                            D3D12_HEAP_FLAG_NONE,
                            &uploadDescription,
                            D3D12_RESOURCE_STATE_GENERIC_READ,
                            nullptr,
                            IID_PPV_ARGS(&uploadResource)),
                        failureMessage);

                    std::uint8_t* mapped = nullptr;
                    ThrowIfFailed(uploadResource->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), failureMessage);
                    std::memset(mapped, 0, static_cast<std::size_t>(uploadSize));
                    uploadResource->Unmap(0, nullptr);

                    for (UINT subresource = 0; subresource < subresourceCount; ++subresource)
                    {
                        D3D12_TEXTURE_COPY_LOCATION destination{};
                        destination.pResource = texture;
                        destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                        destination.SubresourceIndex = subresource;

                        D3D12_TEXTURE_COPY_LOCATION source{};
                        source.pResource = uploadResource.Get();
                        source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                        source.PlacedFootprint = footprints[subresource];

                        commandList_->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
                    }

                    frameUploadGarbage_[frameIndex_].push_back(uploadResource);
                };

            initializeTextureToZero(sceneSssrBrdfTexture_.Get(), 1, "Failed to initialize SSSR BRDF texture.");
            initializeTextureToZero(sceneSssrEnvironmentCubeTexture_.Get(), 6, "Failed to initialize SSSR environment cube texture.");

            const D3D12_RESOURCE_BARRIER sssrInputReadyBarriers[] =
            {
                TransitionBarrier(sceneSssrBrdfTexture_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneSssrEnvironmentCubeTexture_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
            };
            commandList_->ResourceBarrier(static_cast<UINT>(std::size(sssrInputReadyBarriers)), sssrInputReadyBarriers);

            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format = kSceneColorFormat;
            srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.Texture2D.MipLevels = 1;

            sceneDescriptorAllocator_.Allocate(&sceneSssrDenoisedSrvCpu_, &sceneSssrDenoisedSrvGpu_);
            device_->CreateShaderResourceView(sceneSssrDenoisedTexture_.Get(), &srvDesc, sceneSssrDenoisedSrvCpu_);

            D3D12_SHADER_RESOURCE_VIEW_DESC brdfSrvDesc{};
            brdfSrvDesc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            brdfSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            brdfSrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            brdfSrvDesc.Texture2D.MipLevels = 1;
            sceneDescriptorAllocator_.Allocate(&sceneSssrBrdfSrvCpu_, &sceneSssrBrdfSrvGpu_);
            device_->CreateShaderResourceView(sceneSssrBrdfTexture_.Get(), &brdfSrvDesc, sceneSssrBrdfSrvCpu_);

            D3D12_SHADER_RESOURCE_VIEW_DESC cubeSrvDesc{};
            cubeSrvDesc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            cubeSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
            cubeSrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            cubeSrvDesc.TextureCube.MipLevels = 1;
            sceneDescriptorAllocator_.Allocate(&sceneSssrEnvironmentCubeSrvCpu_, &sceneSssrEnvironmentCubeSrvGpu_);
            device_->CreateShaderResourceView(sceneSssrEnvironmentCubeTexture_.Get(), &cubeSrvDesc, sceneSssrEnvironmentCubeSrvCpu_);

            const size_t scratchSize = ffxGetScratchMemorySizeDX12(FFX_SSSR_CONTEXT_COUNT);
            sceneFfxSssrScratchBuffer_.assign(scratchSize, 0);
            FfxErrorCode ffxError = ffxGetInterfaceDX12(
                &sceneFfxSssrBackendInterface_,
                ffxGetDeviceDX12(device_.Get()),
                sceneFfxSssrScratchBuffer_.data(),
                sceneFfxSssrScratchBuffer_.size(),
                FFX_SSSR_CONTEXT_COUNT);
            if (ffxError != FFX_OK)
            {
                throw std::runtime_error("Failed to initialize FidelityFX SSSR DX12 backend.");
            }

            FfxSssrContextDescription contextDescription{};
            contextDescription.flags = FFX_SSSR_ENABLE_DEPTH_INVERTED;
            contextDescription.renderSize = { sceneSssrTextureWidth_, sceneSssrTextureHeight_ };
            contextDescription.normalsHistoryBufferFormat = ffxGetSurfaceFormatDX12(DXGI_FORMAT_R8G8B8A8_UNORM);
            contextDescription.backendInterface = sceneFfxSssrBackendInterface_;
            ffxError = ffxSssrContextCreate(&sceneFfxSssrContext_, &contextDescription);
            if (ffxError != FFX_OK)
            {
                throw std::runtime_error("Failed to create FidelityFX SSSR context.");
            }
            sceneFfxSssrContextCreated_ = true;
            sceneSssrContextWidth_ = sceneSssrTextureWidth_;
            sceneSssrContextHeight_ = sceneSssrTextureHeight_;
        }

        void CreateSssrPipelines()
        {
            const std::filesystem::path shaderDirectory = std::filesystem::path(__FILE__).has_parent_path()
                ? std::filesystem::path(__FILE__).parent_path()
                : std::filesystem::current_path();
            auto shaderSourcePath = [&](const char* fileName) -> std::string
                {
                    return (shaderDirectory / fileName).generic_string();
                };

            const std::string kLightingVertexShaderSource = loadRendererShaderSource("LightingVertex.hlsl");
            const std::string kSssrCompositePixelShaderSource = loadRendererShaderSource("SssrCompositePixel.hlsl");

            const std::string lightingVertexShaderPath = shaderSourcePath("LightingVertex.hlsl");
            const std::string sssrCompositePixelShaderPath = shaderSourcePath("SssrCompositePixel.hlsl");

            auto compileShader = [&](std::string_view source, const std::string& sourcePath, const char* entryPoint, const char* target) -> CompiledShader
                {
                    std::string errorMessage;
                    CompiledShader shader = CompileShaderDxil(source, sourcePath.c_str(), entryPoint, target, &errorMessage);
                    if (shader.bytecode == nullptr)
                    {
                        throw std::runtime_error(errorMessage.empty() ? "Failed to compile SSSR shader." : errorMessage);
                    }
                    return shader;
                };

            const CompiledShader lightingVertexShader = compileShader(kLightingVertexShaderSource, lightingVertexShaderPath, "main", "vs_6_6");
            const CompiledShader compositePixelShader = compileShader(kSssrCompositePixelShaderSource, sssrCompositePixelShaderPath, "main", "ps_6_6");

            D3D12_DESCRIPTOR_RANGE sssrRanges[7]{};
            for (UINT index = 0; index < 7; ++index)
            {
                sssrRanges[index].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
                sssrRanges[index].NumDescriptors = 1;
                sssrRanges[index].BaseShaderRegister = index;
                sssrRanges[index].OffsetInDescriptorsFromTableStart = 0;
            }

            D3D12_ROOT_PARAMETER sssrRootParameters[9]{};
            sssrRootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            sssrRootParameters[0].Descriptor.ShaderRegister = 0;
            sssrRootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            sssrRootParameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            sssrRootParameters[1].Descriptor.ShaderRegister = 1;
            sssrRootParameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            for (UINT index = 0; index < 7; ++index)
            {
                sssrRootParameters[index + 2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                sssrRootParameters[index + 2].DescriptorTable.NumDescriptorRanges = 1;
                sssrRootParameters[index + 2].DescriptorTable.pDescriptorRanges = &sssrRanges[index];
                sssrRootParameters[index + 2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            }

            D3D12_STATIC_SAMPLER_DESC sssrSampler{};
            sssrSampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            sssrSampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            sssrSampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            sssrSampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            sssrSampler.ShaderRegister = 0;
            sssrSampler.RegisterSpace = 0;
            sssrSampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            sssrSampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            sssrSampler.MinLOD = 0.0f;
            sssrSampler.MaxLOD = D3D12_FLOAT32_MAX;

            D3D12_ROOT_SIGNATURE_DESC sssrRootSignatureDesc{};
            sssrRootSignatureDesc.NumParameters = static_cast<UINT>(std::size(sssrRootParameters));
            sssrRootSignatureDesc.pParameters = sssrRootParameters;
            sssrRootSignatureDesc.NumStaticSamplers = 1;
            sssrRootSignatureDesc.pStaticSamplers = &sssrSampler;
            sssrRootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

            ComPtr<ID3DBlob> sssrRootSignatureBlob;
            ComPtr<ID3DBlob> sssrRootSignatureError;
            ThrowIfFailed(
                D3D12SerializeRootSignature(&sssrRootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sssrRootSignatureBlob, &sssrRootSignatureError),
                "Failed to serialize SSSR root signature.");
            ThrowIfFailed(
                device_->CreateRootSignature(0, sssrRootSignatureBlob->GetBufferPointer(), sssrRootSignatureBlob->GetBufferSize(), IID_PPV_ARGS(&sceneSssrRootSignature_)),
                "Failed to create SSSR root signature.");

            auto createFullscreenPso = [&](const CompiledShader& pixelShader, ComPtr<ID3D12PipelineState>& outPso, DXGI_FORMAT rtvFormat)
                {
                    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
                    psoDesc.pRootSignature = sceneSssrRootSignature_.Get();
                    psoDesc.VS = { lightingVertexShader.bytecode->GetBufferPointer(), lightingVertexShader.bytecode->GetBufferSize() };
                    psoDesc.PS = { pixelShader.bytecode->GetBufferPointer(), pixelShader.bytecode->GetBufferSize() };
                    psoDesc.BlendState = {};
                    psoDesc.BlendState.RenderTarget[0].BlendEnable = TRUE;
                    psoDesc.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_ONE;
                    psoDesc.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_ONE;
                    psoDesc.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
                    psoDesc.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ZERO;
                    psoDesc.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ONE;
                    psoDesc.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
                    psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
                    psoDesc.SampleMask = UINT_MAX;
                    psoDesc.RasterizerState = {};
                    psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
                    psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
                    psoDesc.RasterizerState.DepthClipEnable = TRUE;
                    psoDesc.DepthStencilState = {};
                    psoDesc.DepthStencilState.DepthEnable = FALSE;
                    psoDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
                    psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
                    psoDesc.NumRenderTargets = 1;
                    psoDesc.RTVFormats[0] = rtvFormat;
                    psoDesc.SampleDesc.Count = 1;
                    ThrowIfFailed(device_->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&outPso)),
                        "Failed to create SSSR pipeline state.");
                };

            createFullscreenPso(compositePixelShader, sceneSssrCompositePso_, kSceneColorFormat);

            EnsureConstantBufferCapacity(
                sceneSssrConstantBuffer_,
                sceneSssrConstantBufferMapped_,
                sceneSssrConstantBufferCapacity_,
                AlignConstantBufferSize(sizeof(SssrPassConstants)));
        }

        void ExecuteSssrPasses(
            const Mat4f& viewMatrix,
            const Mat4f& projectionMatrix,
            const Mat4f& viewProj,
            const Mat4f& previousViewProj,
            const ResolvedSssrSettings& settings)
        {
            if (!settings.enabled
                || sceneSssrRootSignature_ == nullptr
                || sceneSssrCompositePso_ == nullptr
                || sceneColorTexture_ == nullptr
                || sceneGBufferNormalTexture_ == nullptr
                || sceneGBufferMaterialTexture_ == nullptr
                || sceneSssrMotionTexture_ == nullptr
                || sceneDepthTexture_ == nullptr
                || scenePostProcessVolumeSrvGpu_.ptr == 0)
            {
                return;
            }

            const UINT traceWidth = sceneWidth_;
            const UINT traceHeight = sceneHeight_;
            EnsureSssrResources(traceWidth, traceHeight);

            SssrPassConstants passConstants{};
            ToColumnMajorMatrix(viewProj, passConstants.viewProj);
            passConstants.screenSize[0] = static_cast<float>(sceneWidth_);
            passConstants.screenSize[1] = static_cast<float>(sceneHeight_);
            passConstants.screenSize[2] = sceneWidth_ > 0 ? 1.0f / static_cast<float>(sceneWidth_) : 0.0f;
            passConstants.screenSize[3] = sceneHeight_ > 0 ? 1.0f / static_cast<float>(sceneHeight_) : 0.0f;
            passConstants.traceSize[0] = static_cast<float>(sceneSssrTextureWidth_);
            passConstants.traceSize[1] = static_cast<float>(sceneSssrTextureHeight_);
            passConstants.traceSize[2] = sceneSssrTextureWidth_ > 0 ? 1.0f / static_cast<float>(sceneSssrTextureWidth_) : 0.0f;
            passConstants.traceSize[3] = sceneSssrTextureHeight_ > 0 ? 1.0f / static_cast<float>(sceneSssrTextureHeight_) : 0.0f;
            passConstants.frameParams[0] = static_cast<float>(textureStreamingFrame_ % 1024u);
            passConstants.frameParams[1] = 0.0f;
            passConstants.frameParams[2] = 1.0f;
            passConstants.frameParams[3] = 0.0f;
            std::memcpy(sceneSssrConstantBufferMapped_, &passConstants, sizeof(SssrPassConstants));

            D3D12_VIEWPORT fullViewport{};
            fullViewport.TopLeftX = 0.0f;
            fullViewport.TopLeftY = 0.0f;
            fullViewport.Width = static_cast<float>(sceneWidth_);
            fullViewport.Height = static_cast<float>(sceneHeight_);
            fullViewport.MinDepth = 0.0f;
            fullViewport.MaxDepth = 1.0f;

            D3D12_RECT fullScissor{};
            fullScissor.left = 0;
            fullScissor.top = 0;
            fullScissor.right = static_cast<LONG>(sceneWidth_);
            fullScissor.bottom = static_cast<LONG>(sceneHeight_);

            const D3D12_RESOURCE_BARRIER ffxPrepareBarriers[] =
            {
                TransitionBarrier(sceneDepthTexture_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneColorTexture_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneGBufferNormalTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneGBufferMaterialTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneSssrMotionTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneSssrDenoisedTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
            };
            commandList_->ResourceBarrier(static_cast<UINT>(std::size(ffxPrepareBarriers)), ffxPrepareBarriers);

            FfxSssrDispatchDescription dispatchDescription{};
            dispatchDescription.commandList = ffxGetCommandListDX12(commandList_.Get());
            dispatchDescription.color = ffxGetResourceDX12(
                sceneColorTexture_.Get(),
                ffxGetResourceDescriptionDX12(sceneColorTexture_.Get()),
                L"Neo SSSR Input Color",
                FFX_RESOURCE_STATE_COMPUTE_READ);
            dispatchDescription.depth = ffxGetResourceDX12(
                sceneDepthTexture_.Get(),
                ffxGetResourceDescriptionDX12(sceneDepthTexture_.Get()),
                L"Neo SSSR Depth",
                FFX_RESOURCE_STATE_COMPUTE_READ);
            dispatchDescription.motionVectors = ffxGetResourceDX12(
                sceneSssrMotionTexture_.Get(),
                ffxGetResourceDescriptionDX12(sceneSssrMotionTexture_.Get()),
                L"Neo SSSR Motion Vectors",
                FFX_RESOURCE_STATE_COMPUTE_READ);
            dispatchDescription.normal = ffxGetResourceDX12(
                sceneGBufferNormalTexture_.Get(),
                ffxGetResourceDescriptionDX12(sceneGBufferNormalTexture_.Get()),
                L"Neo SSSR Normal",
                FFX_RESOURCE_STATE_COMPUTE_READ);
            dispatchDescription.materialParameters = ffxGetResourceDX12(
                sceneGBufferMaterialTexture_.Get(),
                ffxGetResourceDescriptionDX12(sceneGBufferMaterialTexture_.Get()),
                L"Neo SSSR Roughness",
                FFX_RESOURCE_STATE_COMPUTE_READ);
            dispatchDescription.environmentMap = ffxGetResourceDX12(
                sceneSssrEnvironmentCubeTexture_.Get(),
                ffxGetResourceDescriptionDX12(sceneSssrEnvironmentCubeTexture_.Get()),
                L"Neo SSSR Environment",
                FFX_RESOURCE_STATE_COMPUTE_READ);
            dispatchDescription.brdfTexture = ffxGetResourceDX12(
                sceneSssrBrdfTexture_.Get(),
                ffxGetResourceDescriptionDX12(sceneSssrBrdfTexture_.Get()),
                L"Neo SSSR BRDF",
                FFX_RESOURCE_STATE_COMPUTE_READ);
            dispatchDescription.output = ffxGetResourceDX12(
                sceneSssrDenoisedTexture_.Get(),
                ffxGetResourceDescriptionDX12(sceneSssrDenoisedTexture_.Get(), FFX_RESOURCE_USAGE_UAV),
                L"Neo SSSR Output",
                FFX_RESOURCE_STATE_UNORDERED_ACCESS);

            const Mat4f invProjection = InverseMatrix(projectionMatrix);
            const Mat4f invView = InverseMatrix(viewMatrix);
            ToColumnMajorMatrix(cachedInverseViewProj_, dispatchDescription.invViewProjection);
            ToColumnMajorMatrix(projectionMatrix, dispatchDescription.projection);
            ToColumnMajorMatrix(invProjection, dispatchDescription.invProjection);
            ToColumnMajorMatrix(viewMatrix, dispatchDescription.view);
            ToColumnMajorMatrix(invView, dispatchDescription.invView);
            ToColumnMajorMatrix(previousViewProj, dispatchDescription.prevViewProjection);
            dispatchDescription.renderSize = { sceneSssrTextureWidth_, sceneSssrTextureHeight_ };
            dispatchDescription.motionVectorScale = { 1.0f, 1.0f };
            dispatchDescription.iblFactor = settings.iblFactor;
            dispatchDescription.normalUnPackMul = 2.0f;
            dispatchDescription.normalUnPackAdd = -1.0f;
            dispatchDescription.roughnessChannel = 1;
            dispatchDescription.isRoughnessPerceptual = false;
            dispatchDescription.temporalStabilityFactor = settings.temporalStabilityFactor;
            dispatchDescription.depthBufferThickness = settings.depthBufferThickness;
            dispatchDescription.roughnessThreshold = settings.roughnessThreshold;
            dispatchDescription.varianceThreshold = settings.varianceThreshold;
            dispatchDescription.maxTraversalIntersections = static_cast<uint32_t>(settings.maxTraversalIntersections);
            dispatchDescription.minTraversalOccupancy = static_cast<uint32_t>(settings.minTraversalOccupancy);
            dispatchDescription.mostDetailedMip = static_cast<uint32_t>(settings.mostDetailedMip);
            dispatchDescription.samplesPerQuad = static_cast<uint32_t>(settings.samplesPerQuad);
            dispatchDescription.temporalVarianceGuidedTracingEnabled = settings.temporalVarianceGuidedTracingEnabled ? 1 : 0;

            {
                GpuTimingScope traceScope(*this, "FidelityFX SSSR");
                const FfxErrorCode ffxError = ffxSssrContextDispatch(&sceneFfxSssrContext_, &dispatchDescription);
                if (ffxError != FFX_OK)
                {
                    throw std::runtime_error("FidelityFX SSSR dispatch failed.");
                }
            }

            const D3D12_RESOURCE_BARRIER compositeBarriers[] =
            {
                TransitionBarrier(sceneSssrDenoisedTexture_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneColorTexture_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                TransitionBarrier(sceneGBufferNormalTexture_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneGBufferMaterialTexture_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneSssrMotionTexture_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
            };
            commandList_->ResourceBarrier(static_cast<UINT>(std::size(compositeBarriers)), compositeBarriers);

            ID3D12DescriptorHeap* sceneDescriptorHeaps[] = { sceneSrvHeap_.Get() };
            commandList_->SetDescriptorHeaps(1, sceneDescriptorHeaps);
            commandList_->SetGraphicsRootSignature(sceneSssrRootSignature_.Get());
            commandList_->SetGraphicsRootConstantBufferView(0, sceneLightingConstantBuffer_->GetGPUVirtualAddress());
            commandList_->SetGraphicsRootConstantBufferView(1, sceneSssrConstantBuffer_->GetGPUVirtualAddress());
            commandList_->SetGraphicsRootDescriptorTable(2, sceneGBufferAlbedoSrvGpu_);
            commandList_->SetGraphicsRootDescriptorTable(3, sceneGBufferNormalSrvGpu_);
            commandList_->SetGraphicsRootDescriptorTable(4, sceneGBufferMaterialSrvGpu_);
            commandList_->SetGraphicsRootDescriptorTable(5, sceneDepthSrvGpu_);
            commandList_->SetGraphicsRootDescriptorTable(6, sceneColorSceneSrvGpu_);
            commandList_->SetGraphicsRootDescriptorTable(7, scenePostProcessVolumeSrvGpu_);
            commandList_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

            {
                GpuTimingScope compositeScope(*this, "SSSR Composite");
                commandList_->SetGraphicsRootDescriptorTable(8, sceneSssrDenoisedSrvGpu_);
                commandList_->RSSetViewports(1, &fullViewport);
                commandList_->RSSetScissorRects(1, &fullScissor);
                commandList_->OMSetRenderTargets(1, &sceneColorRtv_, FALSE, nullptr);
                commandList_->SetPipelineState(sceneSssrCompositePso_.Get());
                commandList_->DrawInstanced(3, 1, 0, 0);
            }

            const D3D12_RESOURCE_BARRIER restoreDepthBarrier =
                TransitionBarrier(sceneDepthTexture_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            commandList_->ResourceBarrier(1, &restoreDepthBarrier);
        }
