# Neo Engine

Launcher-first engine bootstrap with DX12, ImGui, and Jolt wired in locally.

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
- Supports Unreal-style viewport camera controls: hold `RMB` to look, then use `WASD` to fly.
- Includes transform controls for position, rotation, and scale in the Inspector.
- Includes a compact `Stats` button in the viewport header to choose `FPS`, `ms`, or `FPS + ms`.
- Supports content import into the project `Content` folder from the drawer context menu.

## Local dependencies

- `third_party/imgui` is cloned from the ImGui repository.
- `third_party/JoltPhysics` is cloned from the official Jolt Physics repository.

## Build

Open the folder in Visual Studio and build the `NeoEngine` target.

Launchables:

- `NeoEngine.exe` in the repo root after every build.
- `out/build/vs2026-debug/bin/Debug/NeoEngine.exe`

Hotkeys:

- `Ctrl+Space` toggles the content drawer.
- `Ctrl+S` saves the current project.
- `RMB` rotates the editor camera in the viewport.
- `RMB + WASD` moves the editor camera.

## Notes

- This is still a Windows-first shell around a platform-neutral core.
- The next major work is deeper engine modularization and better asset/import pipelines.
