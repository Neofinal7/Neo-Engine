MaterialX Integration

This folder contains the engine-local MaterialX bridge used by Neo Engine.

Reference material:
- `third_party/MaterialX/documents/DeveloperGuide/MainPage.md`
- `third_party/MaterialX/documents/DeveloperGuide/ShaderGeneration.md`
- `third_party/MaterialX/documents/DeveloperGuide/Viewer.md`

The engine writes and reads `.mtlx` material documents using the MaterialX
`standard_surface` / `surfacematerial` layout and then generates the DX12
material shader source from those documents at load time.
