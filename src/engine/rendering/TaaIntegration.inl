// TAA integration helpers: resolve execution, history ping-pong, and anti-aliasing mode dispatch.
// This file is included by EngineAppRendererPart2.inl and lives inside Dx12Renderer.

        void ResetAntialiasingState()
        {
            sceneSmaaResolvedThisFrame_ = false;
            sceneAaResolvedThisFrame_ = false;
            sceneAaResolvedSrvGpu_ = {};
        }

        void ExecuteTaaPasses(
            const ProjectSettingsState& projectSettings,
            const Mat4f& viewProjUnjittered,
            const Mat4f& previousViewProjUnjittered,
            const Vec3f& cameraPosition)
        {
            const bool taaReady = sceneWidth_ > 0
                && sceneHeight_ > 0
                && sceneColorTexture_ != nullptr
                && sceneDepthTexture_ != nullptr
                && sceneSssrMotionTexture_ != nullptr
                && sceneTaaHistoryTextureA_ != nullptr
                && sceneTaaHistoryTextureB_ != nullptr
                && sceneTaaMetadataTextureA_ != nullptr
                && sceneTaaMetadataTextureB_ != nullptr
                && sceneTaaRootSignature_ != nullptr
                && sceneTaaResolvePso_ != nullptr
                && sceneColorSceneSrvGpu_.ptr != 0
                && sceneDepthSrvGpu_.ptr != 0
                && sceneSssrMotionSrvGpu_.ptr != 0
                && sceneTaaHistorySrvGpuA_.ptr != 0
                && sceneTaaHistorySrvGpuB_.ptr != 0
                && sceneTaaMetadataSrvGpuA_.ptr != 0
                && sceneTaaMetadataSrvGpuB_.ptr != 0;
            if (!taaReady)
            {
                return;
            }

            const bool writeHistoryA = sceneTaaHistoryWriteToA_;
            ID3D12Resource* historyWriteTexture = writeHistoryA ? sceneTaaHistoryTextureA_.Get() : sceneTaaHistoryTextureB_.Get();
            ID3D12Resource* metadataWriteTexture = writeHistoryA ? sceneTaaMetadataTextureA_.Get() : sceneTaaMetadataTextureB_.Get();
            const D3D12_CPU_DESCRIPTOR_HANDLE historyWriteRtvs[] =
            {
                writeHistoryA ? sceneTaaHistoryRtvA_ : sceneTaaHistoryRtvB_,
                writeHistoryA ? sceneTaaMetadataRtvA_ : sceneTaaMetadataRtvB_
            };
            const D3D12_GPU_DESCRIPTOR_HANDLE historyWriteSrv = writeHistoryA ? sceneTaaHistorySrvGpuA_ : sceneTaaHistorySrvGpuB_;
            const D3D12_GPU_DESCRIPTOR_HANDLE historyReadSrv = writeHistoryA ? sceneTaaHistorySrvGpuB_ : sceneTaaHistorySrvGpuA_;
            const D3D12_GPU_DESCRIPTOR_HANDLE metadataReadSrv = writeHistoryA ? sceneTaaMetadataSrvGpuB_ : sceneTaaMetadataSrvGpuA_;

            const D3D12_RESOURCE_BARRIER beginBarriers[] =
            {
                TransitionBarrier(sceneColorTexture_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneDepthTexture_.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(historyWriteTexture, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
                TransitionBarrier(metadataWriteTexture, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET)
            };
            commandList_->ResourceBarrier(static_cast<UINT>(std::size(beginBarriers)), beginBarriers);

            D3D12_VIEWPORT viewport{};
            viewport.TopLeftX = 0.0f;
            viewport.TopLeftY = 0.0f;
            viewport.Width = static_cast<float>(sceneWidth_);
            viewport.Height = static_cast<float>(sceneHeight_);
            viewport.MinDepth = 0.0f;
            viewport.MaxDepth = 1.0f;
            commandList_->RSSetViewports(1, &viewport);

            D3D12_RECT scissor{};
            scissor.left = 0;
            scissor.top = 0;
            scissor.right = static_cast<LONG>(sceneWidth_);
            scissor.bottom = static_cast<LONG>(sceneHeight_);
            commandList_->RSSetScissorRects(1, &scissor);

            ID3D12DescriptorHeap* sceneDescriptorHeaps[] = { sceneSrvHeap_.Get() };
            commandList_->SetDescriptorHeaps(1, sceneDescriptorHeaps);
            commandList_->OMSetRenderTargets(static_cast<UINT>(std::size(historyWriteRtvs)), historyWriteRtvs, FALSE, nullptr);
            commandList_->SetGraphicsRootSignature(sceneTaaRootSignature_.Get());
            commandList_->SetPipelineState(sceneTaaResolvePso_.Get());

            std::array<float, 52> taaConstants{};
            const Mat4f inverseViewProjUnjittered = InverseMatrix(viewProjUnjittered);
            taaConstants[0] = 1.0f / static_cast<float>(sceneWidth_);
            taaConstants[1] = 1.0f / static_cast<float>(sceneHeight_);
            taaConstants[2] = static_cast<float>(sceneWidth_);
            taaConstants[3] = static_cast<float>(sceneHeight_);
            taaConstants[4] = sceneTaaCurrentJitterPixels_[0];
            taaConstants[5] = sceneTaaCurrentJitterPixels_[1];
            taaConstants[6] = sceneTaaPreviousJitterPixels_[0];
            taaConstants[7] = sceneTaaPreviousJitterPixels_[1];
            taaConstants[8] = std::clamp(projectSettings.taaHistoryWeight, 0.0f, 0.995f);
            taaConstants[9] = std::clamp(projectSettings.taaClampGamma, 0.0f, 4.0f);
            taaConstants[10] = std::clamp(projectSettings.taaMotionRejection, 1.0f, 2048.0f);
            taaConstants[11] = std::clamp(projectSettings.taaDepthRejection, 0.00001f, 1.0f);
            taaConstants[12] = std::clamp(projectSettings.taaSharpness, 0.0f, 1.0f);
            taaConstants[13] = sceneTaaHistoryValid_ ? 1.0f : 0.0f;
            taaConstants[14] = 0.0f;
            taaConstants[15] = 0.0f;
            ToColumnMajorMatrix(inverseViewProjUnjittered, taaConstants.data() + 16);
            ToColumnMajorMatrix(previousViewProjUnjittered, taaConstants.data() + 32);
            taaConstants[48] = cameraPosition.x;
            taaConstants[49] = cameraPosition.y;
            taaConstants[50] = cameraPosition.z;
            taaConstants[51] = 0.0f;

            commandList_->SetGraphicsRoot32BitConstants(0, static_cast<UINT>(taaConstants.size()), taaConstants.data(), 0);
            commandList_->SetGraphicsRootDescriptorTable(1, sceneColorSceneSrvGpu_);
            commandList_->SetGraphicsRootDescriptorTable(2, historyReadSrv);
            commandList_->SetGraphicsRootDescriptorTable(3, sceneSssrMotionSrvGpu_);
            commandList_->SetGraphicsRootDescriptorTable(4, sceneDepthSrvGpu_);
            commandList_->SetGraphicsRootDescriptorTable(5, metadataReadSrv);
            commandList_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

            {
                GpuTimingScope taaScope(*this, "TAA Resolve");
                commandList_->DrawInstanced(3, 1, 0, 0);
            }

            const D3D12_RESOURCE_BARRIER finishBarriers[] =
            {
                TransitionBarrier(historyWriteTexture, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(metadataWriteTexture, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                TransitionBarrier(sceneDepthTexture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE)
            };
            commandList_->ResourceBarrier(static_cast<UINT>(std::size(finishBarriers)), finishBarriers);

            sceneAaResolvedThisFrame_ = true;
            sceneAaResolvedSrvGpu_ = historyWriteSrv;
            sceneTaaHistoryValid_ = true;
            sceneTaaHistoryWriteToA_ = !sceneTaaHistoryWriteToA_;
        }

        void ExecuteAntiAliasingPasses(
            const ProjectSettingsState& projectSettings,
            const Mat4f& viewProjUnjittered,
            const Mat4f& previousViewProjUnjittered,
            const Vec3f& cameraPosition)
        {
            ResetAntialiasingState();

            if (projectSettings.antiAliasingMode != AntiAliasingMode::Taa)
            {
                sceneTaaHistoryValid_ = false;
                sceneTaaHistoryWriteToA_ = false;
            }

            switch (projectSettings.antiAliasingMode)
            {
            case AntiAliasingMode::Smaa:
                ExecuteSmaaPasses(projectSettings);
                if (sceneSmaaResolvedThisFrame_)
                {
                    sceneAaResolvedThisFrame_ = true;
                    sceneAaResolvedSrvGpu_ = sceneSmaaOutputSrvGpu_;
                }
                break;
            case AntiAliasingMode::Taa:
                ExecuteTaaPasses(projectSettings, viewProjUnjittered, previousViewProjUnjittered, cameraPosition);
                break;
            case AntiAliasingMode::None:
            default:
                break;
            }
        }
