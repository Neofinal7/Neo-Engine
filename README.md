# Neo Engine

Launcher-first engine bootstrap with DX12, ImGui, and Jolt wired in locally, now with a real editor viewport path instead of a placeholder UI mock.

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
- Draws a simple 3D scene with a sky gradient, floor, boxes, camera glyphs, selection highlighting, and editor overlays.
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

## Local dependencies

- `third_party/imgui` is cloned from the ImGui repository.
- `third_party/JoltPhysics` is cloned from the official Jolt Physics repository.
- `third_party/ImGuizmo` is included for viewport transform gizmos.

## Build

Open the folder in Visual Studio and build the `NeoEngine` target.

Available presets:

- `vs2026-debug`
- `vs2026-release`

Launchables:

- `NeoEngine.exe` in the repo root after every build.
- `out/build/vs2026-debug/bin/Debug/NeoEngine.exe`
- `out/build/vs2026-release/bin/Release/NeoEngine.exe`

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
- The renderer is still intentionally early-stage. It has a real 3D editor viewport path, but it is not yet a full production mesh/material/light pipeline.
- The current optimization pass is focused on editor FPS and future feature headroom without changing the engine's behavior or rewriting major systems.
- The next major work is real mesh rendering, stronger picking, and deeper play-in-editor/runtime separation.
