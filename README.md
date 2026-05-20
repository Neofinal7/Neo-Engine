# Neo Engine

Launcher-first 3D game engine bootstrap with DX12, ImGui, Jolt, a deferred PBR editor viewport, HLSL shader assets, model import, and a performance-first editor loop.

## What it does now

- Opens a native Windows app and starts in a launcher.
- Lets you create or open projects from the launcher.
- Creates projects inside the folder you browse, with the project name as the folder name.
- Writes a matching `.neo-project` file for each project.
- Saves editor state through `Ctrl+S`.
- Boots Direct3D 12 with a double-buffered swap chain.
- Boots Dear ImGui with docking enabled.
- Boots a Jolt physics world and rebuilds simulated scene bodies for each play-in-editor session.
- Uses a UE-style editor layout with a viewport, outliner, inspector, and bottom content drawer.
- Renders the editor viewport through an offscreen DX12 render target that is presented inside ImGui.
- Uses a deferred PBR renderer with G-buffer targets for base color, normal, roughness, metallic, specular, and depth.
- Runs lighting in a full-screen deferred pass instead of baking hidden ambient or sky lighting into the default scene.
- Keeps an empty viewport physically empty by default; sky and ambient contribution only exist when explicit scene nodes are added.
- Supports directional lights and point lights from the outliner `+` menu, with typeable inspector controls for color, intensity, diffuse/specular strength, softness, position, range, source radius, and visible sun intensity/size.
- Keeps point light range and brightness separate: `Range` controls reach while `Intensity` controls brightness.
- Supports Sky Atmosphere and Sky Light scene nodes from the outliner `+` menu for explicit PBR-compatible sky background and ambient environment lighting.
- Supports sky and atmosphere tuning for zenith, horizon, ground, density, haze, ambient sky light, sun intensity, and sun size.
- Renders the visible sun as a solar white/warm direct light source instead of tinting the sun disc and ring blue from the surrounding atmosphere.
- Supports cube and static mesh scene nodes with transform, shader, mobility, and physics simulation controls.
- Uses mobility and `Simulate Physics` as inspector properties instead of splitting authoring into separate static and dynamic object types.
- Supports runtime-editable physics properties for simulated mesh nodes, including mass, friction, restitution, and linear/angular damping.
- Stores per-mesh collision settings for no collision, simple bounds, custom box bounds with center offsets, or complex static mesh collision.
- Supports importing and loading `.obj`, `.fbx`, `.gltf`, and `.glb` meshes into the project `Content` folder.
- Builds optimized binary `.neo-mesh` sidecars for imported or existing `.fbx`, `.obj`, `.gltf`, and `.glb` assets so runtime/editor mesh loads skip DCC parsers and use direct binary vertex/index payloads.
- Opens imported meshes in a docked Static Mesh Editor from the content drawer, with solid and wireframe preview modes, collision visualization, mesh stats, and asset-level collision settings.
- Supports dragging mesh assets from the content drawer into the viewport to add scene instances.
- Supports importing `.png`, `.jpg`, `.jpeg`, `.tga`, and `.dds` textures into the project `Content` folder.
- Supports authoring material shaders as `.hlsl` assets in Content instead of requiring a material editor.
- Supports material shader assignment on mesh inspectors, with material behavior controlled in HLSL rather than mesh inspector color/roughness/metallic/specular factors.
- Precompiles material shaders during project load with a dedicated shader compilation loading stage to reduce first-frame viewport hitches.
- Converts imported source textures to optimized GPU-native `.dds` files at their original dimensions, removes the copied source images after conversion, and shows a compression overlay while texture work is active.
- Tracks texture residency with an adaptive GPU-memory budget and evicts cold texture resources under budget pressure.
- Uses a bindless texture path for geometry shading: material draws pass texture descriptor indices and shaders fetch from one global SRV descriptor table.
- Reuses persistent scene SRV descriptors through allocator pooling to reduce descriptor churn and per-frame heap pressure.
- Renders the editor viewport every frame so idle FPS reflects the real deferred PBR scene cost instead of a cached-frame shortcut.
- Keeps transform-only scene edits and editor camera redraws on lighter cache paths by avoiding repeated material/texture resolves, unchanged line uploads, unchanged object constant uploads, and unnecessary per-node string copying.
- Avoids idle editor FPS drains with dirty-gated shader and texture validation, cached inverse view-projection lighting constants, cached selected-mesh screen outlines, reusable texture-array upload buffers, and cheaper editor utility paths.
- Supports Unreal-style viewport camera controls: hold `RMB` to look, then use `WASD` to fly.
- Includes translate, rotate, and scale gizmo modes with toolbar buttons and `W`, `R`, `S` hotkeys.
- Supports viewport and outliner selection, including multi-select and selection highlighting.
- Uses geometry-aware viewport picking for mesh-like scene nodes so stacked meshes select by the closest ray hit instead of by broad screen-space bounds.
- Includes transform controls for position, rotation, and scale in the Inspector.
- Supports `Play`, `Pause`, and `Stop` controls for the current play-in-editor flow.
- Supports adding supported scene objects from the outliner `+` menu, including cubes, cameras, lights, sky atmosphere, and sky light.
- Supports deleting selected editor-created scene objects with `Delete`.
- Supports editor undo for scene edits with `Ctrl+Z`.
- Includes a compact `Stats` button in the viewport header to choose `FPS`, `ms`, or `FPS + ms`.
- Supports content import into the project `Content` folder from the drawer context menu.
- Supports folder navigation and right-click folder creation in the content drawer.
- Keeps shader assets inside the `Content/Shaders` folder instead of showing every shader everywhere in the drawer.
- Includes a performance core with a work-stealing job system, task graph, frame pipeline, frame profiler, and pooled memory helpers.
- Uses async asset refresh jobs so the editor can keep the main thread responsive while scanning content.
- Precomputes asset search keys and size labels during refresh so the content drawer scales better as projects grow.
- Caches mesh buffers, textures, shader pipelines, asset metadata, line overlays, and draw descriptors to preserve FPS headroom as engine features grow without skipping full scene renders.

## Shader assets

Shader assets are plain `.hlsl` files stored in the project `Content/Shaders` folder. Create one from the content drawer context menu, assign it to a cube or static mesh in the Inspector, and the renderer compiles it into the material pipeline.

Shader compilation is fully migrated to the modern DirectX Shader Compiler. Neo Engine uses DXC through `dxcapi.h`, `IDxcCompiler3`, `IDxcUtils`, and `IDxcResult`, and targets Shader Model 6.6 profiles such as `vs_6_6` and `ps_6_6`. The legacy FXC path is not used by the engine build.

Material shaders provide an `EvaluateMaterial` function:

```hlsl
MaterialSurface EvaluateMaterial(MaterialInput input)
{
    MaterialSurface surface = DefaultMaterialSurface(input);
    return surface;
}
```

The engine warms material shaders while the project loading screen is visible. Shader compile failures fall back to a safe pipeline so the editor stays usable while the shader is fixed. Once a shader is assigned, mesh inspector texture slots are locked to `HLSL`; material textures can be organized by shader name, for example `Content/Shaders/M_Stone.hlsl` can use texture overrides from `Content/Textures/Stone`.

DXC reflection data is extracted from each compile result and converted with `IDxcUtils::CreateReflection`. The renderer validates reflected shader resource bindings against the existing D3D12 root signature layout before creating pipeline state objects, so material/root-signature mismatches fail with a targeted diagnostic instead of a vague PSO error.

## Texture pipeline

Neo Engine imports common source textures into project content and converts them to optimized `.dds` files for runtime use, preserving the source dimensions and removing the copied `.png`, `.jpg`, `.jpeg`, or `.tga` once conversion succeeds. The compression path writes GPU-native BC1/DXT texture assets with full mip chains, upgrades existing single-mip DXT1 DDS assets in place, prefers optimized files when loading, and tracks resident texture memory against an adaptive budget derived from the active DXGI adapter. Cold textures are released when the budget is exceeded.
Texture streaming and mipmaps had subtle texture performance improvements.

At render time, texture resources are exposed through a bindless descriptor-index path rather than per-draw descriptor table rebinding. Material/object data carries texture indices for base color, normal, metallic, roughness, and specular maps.

This is the first streaming foundation rather than the final asset pipeline. Future work should add semantic compression choices such as BC7 for color and BC5 for normals, plus per-mip residency decisions for true partial texture streaming.

## Physics authoring

Mesh-like scene nodes expose `Mobility` and `Simulate Physics` in the Inspector. Mobility describes whether an object is intended to move at runtime; simulation is a separate checkbox that creates a Jolt runtime body during Play. Simulated bodies rebuild cleanly when Play starts and are cleared on Stop so repeated play-in-editor sessions start from the authored scene state.

Imported mesh assets start with no authored collision by default, so importing a mesh no longer silently creates a box collider. Double-click a mesh in the content drawer to inspect a solid or wireframe preview, collision overlay, triangles, vertices, submeshes, bounds, and collision mode, or drag the mesh from the drawer into the viewport to add an instance. Static mesh instances can use no collision, simple bounds, custom box bounds with center offsets, or complex mesh collision. Simulated mesh instances with no collision fall without generating contacts; simulated mesh instances with complex mesh collision fall back to box collision because Jolt mesh shapes must remain static.

## Mesh pipeline

Neo Engine treats `.fbx`, `.obj`, `.gltf`, and `.glb` files as source meshes and builds `.neo-mesh` sidecars for them on import and when existing projects are opened. The sidecar stores the already-triangulated, tangent-ready, cache-local vertex and index buffers in a compact binary layout, so editor rendering, static mesh previews, viewport picking, and physics/collision paths can load optimized mesh payloads without reparsing the original DCC format.

Existing projects are upgraded in place: source mesh assets under `Content` are queued for conversion during project activation, stale or legacy sidecars are ignored and rebuilt from source, and scenes that still reference a source mesh path resolve to the optimized sidecar instead of reparsing the DCC file. Legacy pre-optimized `.neo-mesh` files without their original source mesh are not supported.

## Rendering model

Neo Engine currently uses an explicit deferred PBR scene model:

- Static meshes write material data into the G-buffer.
- Directional and point lights are evaluated in the deferred lighting pass.
- Geometry pass texture sampling uses bindless descriptor indexing from object constants, so texture selection is data-driven instead of CPU binding calls per draw.
- Point light attenuation is range-bounded without multiplying brightness by range, so close-light blowout is tuned through intensity and source radius instead of shrinking the light's reach.
- Sky Atmosphere draws and contributes only when a Sky Atmosphere node exists.
- Sky Light contributes ambient environment lighting only when a Sky Light node exists.
- The editor and Play mode both render the viewport scene every frame; cache paths are limited to reusable resources, draw descriptors, and unchanged line/object uploads.

## Local dependencies

- `third_party/imgui` is cloned from the ImGui repository.
- `third_party/JoltPhysics` is cloned from the official Jolt Physics repository.
- `third_party/ImGuizmo` is included for viewport transform gizmos.
- `third_party/MaterialX` is vendored because the material graph/editor stack is a core engine dependency.
- Assimp is fetched by CMake for mesh import support.
- Microsoft DirectX Shader Compiler is fetched by CMake from the `Microsoft.Direct3D.DXC` NuGet package for SM 6.6 shader compilation and reflection.

## Build

Clone the engine:

```powershell
git clone https://github.com/Neofinal7/Neo-Engine.git
```

Fast path:

- Double-click `build.bat` or run it from a terminal.
- It validates required local dependencies, configures the `vs2026-dev` preset if needed, and builds the `NeoEngine` target.
- It does not clone or update dependencies during build.
- Repeated builds skip CMake configure when the generated build files are already up to date.

Release build:

```powershell
.\build.bat -Preset vs2026-release -Configuration Release
```

Force CMake configure:

```powershell
.\build.bat -ForceConfigure
```

Optional Ninja presets are available if `ninja.exe` is installed:

```powershell
.\build.bat -Preset ninja-dev
.\build.bat -Preset ninja-release -Configuration Release
```

Visual Studio path:

- Open the folder in Visual Studio and build the `NeoEngine` target.

Preferred preset:

- `vs2026-dev` for local iteration.
- `vs2026-release` for final optimized builds.

Launchables:

- `NeoEngine.exe` in the repo root after every build.

Runtime shader compiler files:

- CMake copies `dxcompiler.dll` and `dxil.dll` next to `NeoEngine.exe` after every build. `dxil.dll` is required for DXIL signing/validation.

Build files live under the normal `build` folder so the repo root stays clean without hiding the build tree.

If you prefer doing it manually from a shell:

```powershell
.\build.ps1
```

Hotkeys:

- `Ctrl+Space` toggles the content drawer.
- `Ctrl+S` saves the current project.
- `Ctrl+Z` undoes the latest editor scene change.
- `Delete` removes selected editor-created scene objects.
- `RMB` rotates the editor camera in the viewport.
- `RMB + WASD` moves the editor camera.
- `W` switches the gizmo to translate.
- `R` switches the gizmo to rotate.
- `S` switches the gizmo to scale.

## Notes

- This is still a Windows-first shell around a platform-neutral core.
- The renderer now has a real deferred PBR foundation, but it is still intentionally engine-side and code/shader-authored rather than a full material-editor workflow.
- The current rendering work prioritizes high FPS, shader compilation speed, cache-friendly editor behavior, and future feature headroom.
- The next major work is deeper runtime/editor separation, richer material tooling, stronger render diagnostics, and broader asset pipeline polish.
