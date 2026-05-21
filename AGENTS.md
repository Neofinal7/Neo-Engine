# Neo Engine Agent Notes

## Build Instructions

Use `build.bat` as the default Windows build entry point. For normal agent work, build with this command:

```powershell
.\build.bat
```

`build.bat` calls `build.ps1` with:

- preset: `vs2026-dev`
- target: `NeoEngine`
- configuration: `RelWithDebInfo`
- output: `NeoEngine.exe` in the repo root

Force CMake regeneration only when build files seem stale:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -ForceConfigure
```

## Shaders Compilation
if you modify or create any shaders you need to compile with DXC to catch any errors so we don't get any headaches in runtime.