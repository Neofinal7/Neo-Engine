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
- Boots a small Jolt physics world with a falling dynamic body.
- Uses a UE-style editor layout with a viewport, outliner, inspector, and bottom content drawer.
- Renders the editor viewport through an offscreen DX12 render target that is presented inside ImGui.
- Uses a deferred PBR renderer with G-buffer targets for base color, normal, roughness, metallic, specular, and depth.
- Runs lighting in a full-screen deferred pass instead of baking hidden ambient or sky lighting into the default scene.
- Keeps an empty viewport physically empty by default; sky and ambient contribution only exist when explicit scene nodes are added.
- Supports directional lights and point lights from the outliner `+` menu, with inspector controls for color, intensity, diffuse/specular strength, softness, position, range, source radius, and falloff.
- Keeps point light range and brightness separate: `Range` controls reach while `Intensity` controls brightness.
- Supports Sky Atmosphere and Sky Light scene nodes from the outliner `+` menu for explicit PBR-compatible sky background and ambient environment lighting.
- Supports sky and atmosphere tuning for zenith, horizon, ground, sun color, density, haze, sun intensity, and sun size.
- Supports static mesh scene nodes with transform, material factor, shader, and asset controls.
- Supports importing and loading `.obj`, `.fbx`, `.gltf`, and `.glb` meshes into the project `Content` folder.
- Supports authoring material shaders as `.hlsl` assets in Content instead of requiring a material editor.
- Precompiles material shaders during project load with a dedicated shader compilation loading stage to reduce first-frame viewport hitches.
- Reuses the cached editor scene pass when the viewport state is unchanged, reducing redundant CPU and GPU work in the editor.
- Supports Unreal-style viewport camera controls: hold `RMB` to look, then use `WASD` to fly.
- Includes translate, rotate, and scale gizmo modes with toolbar buttons and `W`, `R`, `S` hotkeys.
- Supports viewport and outliner selection, including multi-select and selection highlighting.
- Includes transform controls for position, rotation, and scale in the Inspector.
- Supports `Play`, `Pause`, and `Stop` controls for the current play-in-editor flow.
- Supports adding supported scene objects from the outliner `+` menu.
- Supports deleting selected editor-created scene objects with `Delete`.
- Supports editor undo for scene edits with `Ctrl+Z`.
- Includes a compact `Stats` button in the viewport header to choose `FPS`, `ms`, or `FPS + ms`.
- Supports content import into the project `Content` folder from the drawer context menu.
- Includes a performance core with a work-stealing job system, task graph, frame pipeline, frame profiler, and pooled memory helpers.
- Uses async asset refresh jobs so the editor can keep the main thread responsive while scanning content.
- Precomputes asset search keys and size labels during refresh so the content drawer scales better as projects grow.
- Caches mesh buffers, textures, shader pipelines, asset metadata, and scene pass state to preserve FPS headroom as engine features grow.

## Shader assets

Shader assets are plain `.hlsl` files stored in the project `Content` folder. Create one from the content drawer context menu, assign it to a static mesh in the Inspector, and the renderer compiles it into the material pipeline.

Material shaders provide an `EvaluateMaterial` function:

```hlsl
MaterialSurface EvaluateMaterial(MaterialInput input)
{
    MaterialSurface surface;
    surface.BaseColor = input.BaseColor;
    surface.Roughness = input.Roughness;
    surface.Metallic = input.Metallic;
    surface.Specular = input.Specular;
    surface.Normal = input.Normal;
    return surface;
}
```

The engine warms material shaders while the project loading screen is visible. Shader compile failures fall back to a safe pipeline so the editor stays usable while the shader is fixed.

## Rendering model

Neo Engine currently uses an explicit deferred PBR scene model:

- Static meshes write material data into the G-buffer.
- Directional and point lights are evaluated in the deferred lighting pass.
- Point light attenuation is range-bounded without multiplying brightness by range, so close-light blowout is tuned through intensity and source radius instead of shrinking the light's reach.
- Sky Atmosphere draws and contributes only when a Sky Atmosphere node exists.
- Sky Light contributes ambient environment lighting only when a Sky Light node exists.
- Play mode bypasses the cached editor scene pass so runtime motion still updates correctly.

## Local dependencies

- `third_party/imgui` is cloned from the ImGui repository.
- `third_party/JoltPhysics` is cloned from the official Jolt Physics repository.
- `third_party/ImGuizmo` is included for viewport transform gizmos.
- Assimp is fetched by CMake for mesh import support.

## Build

Open the folder in Visual Studio and build the `NeoEngine` target.

Preferred preset:

- `vs2026-release`

Launchables:

- `NeoEngine.exe` in the repo root after every build.

Build files live under the normal `build` folder so the repo root stays clean without hiding the build tree.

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
