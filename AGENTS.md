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

Force CMake regeneration when build files seem stale:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -ForceConfigure
```

## Compile-Time Strategy

Prefer compile-time improvements that reduce repeated parsing and shrink `EngineApp.cpp`.

Good candidates to move from `.inl` to `.h/.cpp`:

- non-template helper functions
- high-churn implementation code
- large string/file/path processing helpers
- renderer/editor code that can be given a clean public declaration
- code included into `EngineApp.cpp` but not requiring anonymous-namespace local state

Keep `.inl` or header definitions for:

- templates
- tiny hot-path inline helpers
- constexpr-heavy code
- code that is intentionally header-only

Do not blindly copy `.inl` files into `.cpp` files. Many current `.inl` files are included inside class bodies or anonymous namespaces. For those, first create proper headers and named types, then move member implementations as `ClassName::MethodName`.

The long-term goal is:

1. Promote shared math, scene, and renderer-facing types to real headers.
2. Create a proper `Dx12Renderer` header/facade.
3. Move renderer implementation chunks out of `.inl` and into `.cpp` files.
