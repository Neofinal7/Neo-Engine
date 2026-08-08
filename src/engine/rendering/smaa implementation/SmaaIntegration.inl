// SMAA integration helpers: shader pipeline creation, LUT upload, and three-pass execution.
// This file is included by EngineAppRendererPart2.inl and lives inside Dx12Renderer.

        std::string SmaaVariantKey(const ProjectSettingsState& settings) const
        {
            return BuildSmaaVariantKey(settings);
        }

        std::string SmaaDefineBlock(ProjectSettingsState settings) const
        {
            return BuildSmaaDefineBlock(settings);
        }

        CompiledShader CompileSmaaShaderVariant(
            const std::filesystem::path& shaderPath,
            const char* entryPoint,
            const char* target,
            const std::string& defineBlock,
            std::string* outError) const
        {
            std::ifstream file(shaderPath, std::ios::binary);
            if (!file)
            {
                NEO_LOG_ERRORF("Shaders", "Failed to open SMAA shader file: %s.", shaderPath.generic_string().c_str());
                if (outError != nullptr)
                {
                    *outError = "Failed to open shader file: " + shaderPath.generic_string();
                }
                return {};
            }

            std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            if (source.size() >= 3
                && static_cast<unsigned char>(source[0]) == 0xEF
                && static_cast<unsigned char>(source[1]) == 0xBB
                && static_cast<unsigned char>(source[2]) == 0xBF)
            {
                source.erase(0, 3);
            }

            const std::string compiledSource = defineBlock + source;
            NEO_LOG_DEBUGF(
                "Shaders",
                "Compiling SMAA shader file=%s entry=%s target=%s variantBytes=%zu.",
                shaderPath.generic_string().c_str(),
                entryPoint != nullptr ? entryPoint : "<default>",
                target != nullptr ? target : "<default>",
                compiledSource.size());
            return CompileShaderDxil(compiledSource, shaderPath.generic_string().c_str(), entryPoint, target, outError);
        }

        SmaaPipelineVariant& EnsureSmaaPipelineVariant(const ProjectSettingsState& settings)
        {
            ProjectSettingsState normalizedSettings = settings;
            ClampSmaaSettings(normalizedSettings);

            const std::string variantKey = SmaaVariantKey(normalizedSettings);
            const auto existing = smaaPipelineVariants_.find(variantKey);
            if (existing != smaaPipelineVariants_.end())
            {
                return existing->second;
            }

            NEO_LOG_INFOF("Shaders", "Creating SMAA pipeline variant: %s.", variantKey.c_str());

            const std::filesystem::path sourceFile = std::filesystem::path(__FILE__);
            const std::filesystem::path sourceDirectory = sourceFile.has_parent_path()
                ? sourceFile.parent_path()
                : std::filesystem::current_path();

            const std::filesystem::path edgeShaderPath = sourceDirectory / "SmaaEdgeDetection.hlsl";
            const std::filesystem::path blendShaderPath = sourceDirectory / "SmaaBlendWeights.hlsl";
            const std::filesystem::path neighborhoodShaderPath = sourceDirectory / "SmaaNeighborhoodBlend.hlsl";

            const std::string defineBlock = SmaaDefineBlock(normalizedSettings);

            auto compileShaderFile = [&](const std::filesystem::path& shaderPath, const char* entryPoint, const char* target) -> CompiledShader
                {
                    std::string errorMessage;
                    CompiledShader shader = CompileSmaaShaderVariant(shaderPath, entryPoint, target, defineBlock, &errorMessage);
                    if (shader.bytecode == nullptr)
                    {
                        NEO_LOG_ERRORF("Shaders", "SMAA shader compilation failed for %s: %s.", shaderPath.generic_string().c_str(), errorMessage.c_str());
                        throw std::runtime_error(errorMessage.empty()
                            ? ("Failed to compile SMAA shader: " + shaderPath.generic_string())
                            : errorMessage);
                    }
                    return shader;
                };

            const CompiledShader edgeVs = compileShaderFile(edgeShaderPath, "EdgeDetectionVS", "vs_6_6");
            const CompiledShader edgePs = compileShaderFile(edgeShaderPath, "EdgeDetectionPS", "ps_6_6");
            const CompiledShader blendVs = compileShaderFile(blendShaderPath, "BlendWeightsVS", "vs_6_6");
            const CompiledShader blendPs = compileShaderFile(blendShaderPath, "BlendWeightsPS", "ps_6_6");
            const CompiledShader neighborhoodVs = compileShaderFile(neighborhoodShaderPath, "NeighborhoodVS", "vs_6_6");
            const CompiledShader neighborhoodPs = compileShaderFile(neighborhoodShaderPath, "NeighborhoodPS", "ps_6_6");

            D3D12_DESCRIPTOR_RANGE smaaRanges[3]{};
            for (UINT index = 0; index < 3; ++index)
            {
                smaaRanges[index].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
                smaaRanges[index].NumDescriptors = 1;
                smaaRanges[index].BaseShaderRegister = index;
                smaaRanges[index].OffsetInDescriptorsFromTableStart = 0;
            }

            D3D12_ROOT_PARAMETER smaaRootParameters[4]{};
            smaaRootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            smaaRootParameters[0].Constants.Num32BitValues = 8;
            smaaRootParameters[0].Constants.ShaderRegister = 0;
            smaaRootParameters[0].Constants.RegisterSpace = 0;
            smaaRootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            for (UINT index = 0; index < 3; ++index)
            {
                smaaRootParameters[index + 1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                smaaRootParameters[index + 1].DescriptorTable.NumDescriptorRanges = 1;
                smaaRootParameters[index + 1].DescriptorTable.pDescriptorRanges = &smaaRanges[index];
                smaaRootParameters[index + 1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            }

            D3D12_STATIC_SAMPLER_DESC smaaSamplers[2]{};
            smaaSamplers[0].Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
            smaaSamplers[0].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            smaaSamplers[0].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            smaaSamplers[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            smaaSamplers[0].ShaderRegister = 0;
            smaaSamplers[0].RegisterSpace = 0;
            smaaSamplers[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            smaaSamplers[0].ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            smaaSamplers[0].MinLOD = 0.0f;
            smaaSamplers[0].MaxLOD = D3D12_FLOAT32_MAX;

            smaaSamplers[1].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
            smaaSamplers[1].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            smaaSamplers[1].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            smaaSamplers[1].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            smaaSamplers[1].ShaderRegister = 1;
            smaaSamplers[1].RegisterSpace = 0;
            smaaSamplers[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            smaaSamplers[1].ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            smaaSamplers[1].MinLOD = 0.0f;
            smaaSamplers[1].MaxLOD = D3D12_FLOAT32_MAX;

            D3D12_ROOT_SIGNATURE_DESC smaaRootSignatureDesc{};
            smaaRootSignatureDesc.NumParameters = static_cast<UINT>(std::size(smaaRootParameters));
            smaaRootSignatureDesc.pParameters = smaaRootParameters;
            smaaRootSignatureDesc.NumStaticSamplers = static_cast<UINT>(std::size(smaaSamplers));
            smaaRootSignatureDesc.pStaticSamplers = smaaSamplers;
            smaaRootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

            ValidateShaderRootSignature(edgeVs, D3D12_SHADER_VISIBILITY_VERTEX, smaaRootSignatureDesc, "SMAA edge VS root signature");
            ValidateShaderRootSignature(edgePs, D3D12_SHADER_VISIBILITY_PIXEL, smaaRootSignatureDesc, "SMAA edge PS root signature");
            ValidateShaderRootSignature(blendVs, D3D12_SHADER_VISIBILITY_VERTEX, smaaRootSignatureDesc, "SMAA blend VS root signature");
            ValidateShaderRootSignature(blendPs, D3D12_SHADER_VISIBILITY_PIXEL, smaaRootSignatureDesc, "SMAA blend PS root signature");
            ValidateShaderRootSignature(neighborhoodVs, D3D12_SHADER_VISIBILITY_VERTEX, smaaRootSignatureDesc, "SMAA neighborhood VS root signature");
            ValidateShaderRootSignature(neighborhoodPs, D3D12_SHADER_VISIBILITY_PIXEL, smaaRootSignatureDesc, "SMAA neighborhood PS root signature");

            auto createSmaaPso = [&](const CompiledShader& vs, const CompiledShader& ps, DXGI_FORMAT targetFormat, ComPtr<ID3D12PipelineState>& outPso)
                {
                    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
                    psoDesc.pRootSignature = sceneSmaaRootSignature_.Get();
                    psoDesc.VS = { vs.bytecode->GetBufferPointer(), vs.bytecode->GetBufferSize() };
                    psoDesc.PS = { ps.bytecode->GetBufferPointer(), ps.bytecode->GetBufferSize() };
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
                    psoDesc.DepthStencilState.StencilEnable = FALSE;
                    psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
                    psoDesc.NumRenderTargets = 1;
                    psoDesc.RTVFormats[0] = targetFormat;
                    psoDesc.SampleDesc.Count = 1;
                    ThrowIfFailed(
                        device_->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&outPso)),
                        "Failed to create SMAA pipeline state.");
                };

            SmaaPipelineVariant variant{};
            createSmaaPso(edgeVs, edgePs, DXGI_FORMAT_R8G8_UNORM, variant.edgeDetectionPso);
            createSmaaPso(blendVs, blendPs, DXGI_FORMAT_R8G8B8A8_UNORM, variant.blendWeightsPso);
            createSmaaPso(neighborhoodVs, neighborhoodPs, kSceneColorFormat, variant.neighborhoodBlendPso);

            auto [insertedIt, inserted] = smaaPipelineVariants_.emplace(variantKey, std::move(variant));
            NEO_LOG_INFOF("Shaders", "SMAA pipeline variant ready: %s.", variantKey.c_str());
            return insertedIt->second;
        }

        void CreateSmaaPipelines()
        {
            NEO_LOG_INFO("Shaders", "Creating SMAA root signature and default pipeline variant.");
            D3D12_DESCRIPTOR_RANGE smaaRanges[3]{};
            for (UINT index = 0; index < 3; ++index)
            {
                smaaRanges[index].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
                smaaRanges[index].NumDescriptors = 1;
                smaaRanges[index].BaseShaderRegister = index;
                smaaRanges[index].OffsetInDescriptorsFromTableStart = 0;
            }

            D3D12_ROOT_PARAMETER smaaRootParameters[4]{};
            smaaRootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            smaaRootParameters[0].Constants.Num32BitValues = 8;
            smaaRootParameters[0].Constants.ShaderRegister = 0;
            smaaRootParameters[0].Constants.RegisterSpace = 0;
            smaaRootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            for (UINT index = 0; index < 3; ++index)
            {
                smaaRootParameters[index + 1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                smaaRootParameters[index + 1].DescriptorTable.NumDescriptorRanges = 1;
                smaaRootParameters[index + 1].DescriptorTable.pDescriptorRanges = &smaaRanges[index];
                smaaRootParameters[index + 1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            }

            D3D12_STATIC_SAMPLER_DESC smaaSamplers[2]{};
            smaaSamplers[0].Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
            smaaSamplers[0].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            smaaSamplers[0].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            smaaSamplers[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            smaaSamplers[0].ShaderRegister = 0;
            smaaSamplers[0].RegisterSpace = 0;
            smaaSamplers[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            smaaSamplers[0].ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            smaaSamplers[0].MinLOD = 0.0f;
            smaaSamplers[0].MaxLOD = D3D12_FLOAT32_MAX;

            smaaSamplers[1].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
            smaaSamplers[1].AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            smaaSamplers[1].AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            smaaSamplers[1].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            smaaSamplers[1].ShaderRegister = 1;
            smaaSamplers[1].RegisterSpace = 0;
            smaaSamplers[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            smaaSamplers[1].ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            smaaSamplers[1].MinLOD = 0.0f;
            smaaSamplers[1].MaxLOD = D3D12_FLOAT32_MAX;

            D3D12_ROOT_SIGNATURE_DESC smaaRootSignatureDesc{};
            smaaRootSignatureDesc.NumParameters = static_cast<UINT>(std::size(smaaRootParameters));
            smaaRootSignatureDesc.pParameters = smaaRootParameters;
            smaaRootSignatureDesc.NumStaticSamplers = static_cast<UINT>(std::size(smaaSamplers));
            smaaRootSignatureDesc.pStaticSamplers = smaaSamplers;
            smaaRootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

            ComPtr<ID3DBlob> smaaRootSignatureBlob;
            ComPtr<ID3DBlob> smaaRootSignatureError;
            ThrowIfFailed(
                D3D12SerializeRootSignature(&smaaRootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &smaaRootSignatureBlob, &smaaRootSignatureError),
                "Failed to serialize SMAA root signature.");
            ThrowIfFailed(
                device_->CreateRootSignature(0, smaaRootSignatureBlob->GetBufferPointer(), smaaRootSignatureBlob->GetBufferSize(), IID_PPV_ARGS(&sceneSmaaRootSignature_)),
                "Failed to create SMAA root signature.");
            smaaPipelineVariants_.clear();
            (void)EnsureSmaaPipelineVariant(DefaultProjectSettingsState());
            NEO_LOG_INFO("Shaders", "SMAA pipelines initialized.");
        }

        bool CreateSmaaLookupTexture(
            const std::uint8_t* sourceBytes,
            UINT width,
            UINT height,
            UINT sourceRowPitch,
            DXGI_FORMAT format,
            ComPtr<ID3D12Resource>& outTexture,
            D3D12_CPU_DESCRIPTOR_HANDLE srvCpu)
        {
            if (sourceBytes == nullptr || width == 0 || height == 0 || sourceRowPitch == 0 || srvCpu.ptr == 0)
            {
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
            textureDesc.Format = format;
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
                "Failed to create SMAA lookup texture resource.");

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
                "Failed to create SMAA lookup texture upload buffer.");

            std::uint8_t* mapped = nullptr;
            ThrowIfFailed(uploadResource->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "Failed to map SMAA lookup texture upload buffer.");
            const UINT64 copyRowBytes = std::min<UINT64>(sourceRowPitch, footprint.Footprint.RowPitch);
            for (UINT row = 0; row < height; ++row)
            {
                const std::uint8_t* sourceRow = sourceBytes + static_cast<std::size_t>(row) * sourceRowPitch;
                std::uint8_t* destinationRow = mapped + footprint.Offset + static_cast<std::size_t>(row) * footprint.Footprint.RowPitch;
                std::memcpy(destinationRow, sourceRow, static_cast<std::size_t>(copyRowBytes));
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
            srvDesc.Format = format;
            srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.Texture2D.MipLevels = 1;
            device_->CreateShaderResourceView(outTexture.Get(), &srvDesc, srvCpu);

            frameUploadGarbage_[frameIndex_].push_back(uploadResource);
            return true;
        }

        void EnsureSmaaLookupTextures()
        {
            if (sceneSmaaAreaTexture_ != nullptr && sceneSmaaSearchTexture_ != nullptr)
            {
                return;
            }

            if (sceneSmaaAreaSrvCpu_.ptr == 0)
            {
                sceneDescriptorAllocator_.Allocate(&sceneSmaaAreaSrvCpu_, &sceneSmaaAreaSrvGpu_);
            }
            if (sceneSmaaSearchSrvCpu_.ptr == 0)
            {
                sceneDescriptorAllocator_.Allocate(&sceneSmaaSearchSrvCpu_, &sceneSmaaSearchSrvGpu_);
            }

#include "AreaTex.h"
#include "SearchTex.h"

            if (sceneSmaaAreaTexture_ == nullptr
                && !CreateSmaaLookupTexture(
                    areaTexBytes,
                    AREATEX_WIDTH,
                    AREATEX_HEIGHT,
                    AREATEX_PITCH,
                    DXGI_FORMAT_R8G8_UNORM,
                    sceneSmaaAreaTexture_,
                    sceneSmaaAreaSrvCpu_))
            {
                throw std::runtime_error("Failed to upload SMAA area lookup texture.");
            }

            if (sceneSmaaSearchTexture_ == nullptr
                && !CreateSmaaLookupTexture(
                    searchTexBytes,
                    SEARCHTEX_WIDTH,
                    SEARCHTEX_HEIGHT,
                    SEARCHTEX_PITCH,
                    DXGI_FORMAT_R8_UNORM,
                    sceneSmaaSearchTexture_,
                    sceneSmaaSearchSrvCpu_))
            {
                throw std::runtime_error("Failed to upload SMAA search lookup texture.");
            }
        }

        // SMAA and presentation/tonemap execution now live in the frame render graph assembled by RenderScene.
