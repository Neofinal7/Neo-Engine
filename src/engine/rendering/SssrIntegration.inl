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
            bool halfResolution = true;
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
                    settings.halfResolution = node.postProcessVolume.sssrResolution == SssrResolution::Half;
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

            if (sceneSssrTraceTexture_ != nullptr
                && sceneSssrDenoisedTexture_ != nullptr
                && sceneSssrTextureWidth_ == traceWidth
                && sceneSssrTextureHeight_ == traceHeight)
            {
                return;
            }

            WaitForGpu();

            auto releaseSceneDescriptor = [&](D3D12_CPU_DESCRIPTOR_HANDLE& cpuHandle, D3D12_GPU_DESCRIPTOR_HANDLE& gpuHandle)
                {
                    if (cpuHandle.ptr != 0)
                    {
                        sceneDescriptorAllocator_.Free(cpuHandle);
                        cpuHandle = {};
                        gpuHandle = {};
                    }
                };

            releaseSceneDescriptor(sceneSssrTraceSrvCpu_, sceneSssrTraceSrvGpu_);
            releaseSceneDescriptor(sceneSssrDenoisedSrvCpu_, sceneSssrDenoisedSrvGpu_);

            sceneSssrTraceTexture_.Reset();
            sceneSssrDenoisedTexture_.Reset();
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
            traceDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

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
                    IID_PPV_ARGS(&sceneSssrTraceTexture_)),
                "Failed to create SSSR trace texture.");

            ThrowIfFailed(
                device_->CreateCommittedResource(
                    &heapProps,
                    D3D12_HEAP_FLAG_NONE,
                    &traceDesc,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                    &clearValue,
                    IID_PPV_ARGS(&sceneSssrDenoisedTexture_)),
                "Failed to create SSSR denoised texture.");

            if (!sceneSssrRtvsInitialized_)
            {
                D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = sceneRtvHeap_->GetCPUDescriptorHandleForHeapStart();
                rtvHandle.ptr += static_cast<SIZE_T>(8) * sceneRtvDescriptorSize_;
                sceneSssrTraceRtv_ = rtvHandle;
                rtvHandle.ptr += sceneRtvDescriptorSize_;
                sceneSssrDenoisedRtv_ = rtvHandle;
                sceneSssrRtvsInitialized_ = true;
            }

            device_->CreateRenderTargetView(sceneSssrTraceTexture_.Get(), nullptr, sceneSssrTraceRtv_);
            device_->CreateRenderTargetView(sceneSssrDenoisedTexture_.Get(), nullptr, sceneSssrDenoisedRtv_);

            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format = kSceneColorFormat;
            srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.Texture2D.MipLevels = 1;

            sceneDescriptorAllocator_.Allocate(&sceneSssrTraceSrvCpu_, &sceneSssrTraceSrvGpu_);
            device_->CreateShaderResourceView(sceneSssrTraceTexture_.Get(), &srvDesc, sceneSssrTraceSrvCpu_);

            sceneDescriptorAllocator_.Allocate(&sceneSssrDenoisedSrvCpu_, &sceneSssrDenoisedSrvGpu_);
            device_->CreateShaderResourceView(sceneSssrDenoisedTexture_.Get(), &srvDesc, sceneSssrDenoisedSrvCpu_);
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
            const std::string kSssrTracePixelShaderSource = loadRendererShaderSource("SssrTracePixel.hlsl");
            const std::string kSssrDenoisePixelShaderSource = loadRendererShaderSource("SssrDenoisePixel.hlsl");
            const std::string kSssrCompositePixelShaderSource = loadRendererShaderSource("SssrCompositePixel.hlsl");

            const std::string lightingVertexShaderPath = shaderSourcePath("LightingVertex.hlsl");
            const std::string sssrTracePixelShaderPath = shaderSourcePath("SssrTracePixel.hlsl");
            const std::string sssrDenoisePixelShaderPath = shaderSourcePath("SssrDenoisePixel.hlsl");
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
            const CompiledShader tracePixelShader = compileShader(kSssrTracePixelShaderSource, sssrTracePixelShaderPath, "main", "ps_6_6");
            const CompiledShader denoisePixelShader = compileShader(kSssrDenoisePixelShaderSource, sssrDenoisePixelShaderPath, "main", "ps_6_6");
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

            createFullscreenPso(tracePixelShader, sceneSssrTracePso_, kSceneColorFormat);
            createFullscreenPso(denoisePixelShader, sceneSssrDenoisePso_, kSceneColorFormat);
            createFullscreenPso(compositePixelShader, sceneSssrCompositePso_, kSceneColorFormat);

            EnsureConstantBufferCapacity(
                sceneSssrConstantBuffer_,
                sceneSssrConstantBufferMapped_,
                sceneSssrConstantBufferCapacity_,
                AlignConstantBufferSize(sizeof(SssrPassConstants)));
        }

        void ExecuteSssrPasses(
            const Mat4f& viewProj,
            const ResolvedSssrSettings& settings)
        {
            if (!settings.enabled
                || sceneSssrRootSignature_ == nullptr
                || sceneSssrTracePso_ == nullptr
                || sceneSssrDenoisePso_ == nullptr
                || sceneSssrCompositePso_ == nullptr
                || sceneColorTexture_ == nullptr
                || sceneGBufferNormalTexture_ == nullptr
                || sceneDepthTexture_ == nullptr
                || scenePostProcessVolumeSrvGpu_.ptr == 0)
            {
                return;
            }

            const UINT traceWidth = settings.halfResolution
                ? std::max<UINT>(1u, sceneWidth_ / 2u)
                : sceneWidth_;
            const UINT traceHeight = settings.halfResolution
                ? std::max<UINT>(1u, sceneHeight_ / 2u)
                : sceneHeight_;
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
            passConstants.frameParams[1] = settings.halfResolution ? 1.0f : 0.0f;
            passConstants.frameParams[2] = 1.0f;
            passConstants.frameParams[3] = 0.0f;
            std::memcpy(sceneSssrConstantBufferMapped_, &passConstants, sizeof(SssrPassConstants));

            D3D12_VIEWPORT traceViewport{};
            traceViewport.TopLeftX = 0.0f;
            traceViewport.TopLeftY = 0.0f;
            traceViewport.Width = static_cast<float>(sceneSssrTextureWidth_);
            traceViewport.Height = static_cast<float>(sceneSssrTextureHeight_);
            traceViewport.MinDepth = 0.0f;
            traceViewport.MaxDepth = 1.0f;

            D3D12_RECT traceScissor{};
            traceScissor.left = 0;
            traceScissor.top = 0;
            traceScissor.right = static_cast<LONG>(sceneSssrTextureWidth_);
            traceScissor.bottom = static_cast<LONG>(sceneSssrTextureHeight_);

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

            const D3D12_RESOURCE_BARRIER prepareBarriers[] =
            {
                TransitionBarrier(sceneDepthTexture_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneColorTexture_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneSssrTraceTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                TransitionBarrier(sceneSssrDenoisedTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET)
            };
            commandList_->ResourceBarrier(static_cast<UINT>(std::size(prepareBarriers)), prepareBarriers);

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
                GpuTimingScope traceScope(*this, "SSSR Trace");
                commandList_->RSSetViewports(1, &traceViewport);
                commandList_->RSSetScissorRects(1, &traceScissor);
                commandList_->OMSetRenderTargets(1, &sceneSssrTraceRtv_, FALSE, nullptr);
                commandList_->SetPipelineState(sceneSssrTracePso_.Get());
                const float clearColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                commandList_->ClearRenderTargetView(sceneSssrTraceRtv_, clearColor, 0, nullptr);
                commandList_->DrawInstanced(3, 1, 0, 0);
            }

            const D3D12_RESOURCE_BARRIER denoiseBarrier =
                TransitionBarrier(sceneSssrTraceTexture_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            commandList_->ResourceBarrier(1, &denoiseBarrier);

            {
                GpuTimingScope denoiseScope(*this, "SSSR Denoise");
                commandList_->SetGraphicsRootDescriptorTable(8, sceneSssrTraceSrvGpu_);
                commandList_->OMSetRenderTargets(1, &sceneSssrDenoisedRtv_, FALSE, nullptr);
                commandList_->SetPipelineState(sceneSssrDenoisePso_.Get());
                const float clearColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                commandList_->ClearRenderTargetView(sceneSssrDenoisedRtv_, clearColor, 0, nullptr);
                commandList_->DrawInstanced(3, 1, 0, 0);
            }

            const D3D12_RESOURCE_BARRIER compositeBarriers[] =
            {
                TransitionBarrier(sceneSssrDenoisedTexture_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneColorTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET)
            };
            commandList_->ResourceBarrier(static_cast<UINT>(std::size(compositeBarriers)), compositeBarriers);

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
                TransitionBarrier(sceneDepthTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            commandList_->ResourceBarrier(1, &restoreDepthBarrier);
        }
