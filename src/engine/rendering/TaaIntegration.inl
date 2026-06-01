// TAA integration helpers: resolve execution, history ping-pong, and anti-aliasing mode dispatch.
// This file is included by EngineAppRendererPart2.inl and lives inside Dx12Renderer.

        void ResetAntialiasingState()
        {
            sceneSmaaResolvedThisFrame_ = false;
            sceneAaResolvedThisFrame_ = false;
            sceneAaResolvedSrvGpu_ = {};
        }

        // Anti-aliasing pass execution now lives in the frame render graph assembled by RenderScene.
