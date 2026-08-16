cmake_minimum_required(VERSION 3.24)

project(NeoEngine VERSION 0.1.0 LANGUAGES CXX)

include(FetchContent)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE STRING "" FORCE)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_SOURCE_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_SOURCE_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CMAKE_CURRENT_SOURCE_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${CMAKE_CURRENT_SOURCE_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DISTRIBUTION "${CMAKE_CURRENT_SOURCE_DIR}")

set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(JPH_USE_DX12 OFF CACHE BOOL "" FORCE)
set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
set(JPH_USE_MTL OFF CACHE BOOL "" FORCE)
set(JPH_USE_CPU_COMPUTE OFF CACHE BOOL "" FORCE)
set(JPH_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ASSIMP_TOOLS OFF CACHE BOOL "" FORCE)
set(ASSIMP_INSTALL OFF CACHE BOOL "" FORCE)
set(ASSIMP_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
set(ASSIMP_NO_EXPORT ON CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_OBJ_IMPORTER ON CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_GLTF_IMPORTER ON CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_FBX_IMPORTER ON CACHE BOOL "" FORCE)

set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    assimp
    GIT_REPOSITORY https://github.com/assimp/assimp.git
    GIT_TAG v6.0.4
)
FetchContent_MakeAvailable(assimp)

set(NEO_DXC_VERSION "1.9.2602.17")
FetchContent_Declare(
    dxc
    URL "https://www.nuget.org/api/v2/package/Microsoft.Direct3D.DXC/${NEO_DXC_VERSION}"
    URL_HASH SHA256=95703CA504F1C42B8FC3F0D1C4A7FED56BAE16299CF253D432BC90C24A86AE9A
)
FetchContent_MakeAvailable(dxc)

# SDL3 is vendored into the engine repository. Build only the static runtime
# used by Neo Engine; tests, examples, and installation targets belong to the
# standalone SDL project and are not part of the engine build.
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
set(SDL_UNINSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/SDL3 EXCLUDE_FROM_ALL)

set(NEO_DXC_ARCH "x64")
if (CMAKE_GENERATOR_PLATFORM MATCHES "^[Ww][Ii][Nn]32$" OR CMAKE_GENERATOR_PLATFORM MATCHES "^[Xx]86$")
    set(NEO_DXC_ARCH "x86")
elseif (CMAKE_GENERATOR_PLATFORM MATCHES "^[Aa][Rr][Mm]64$" OR CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|arm64|aarch64")
    set(NEO_DXC_ARCH "arm64")
endif()

set(NEO_DXC_NATIVE_DIR "${dxc_SOURCE_DIR}/build/native")
set(NEO_DXC_BIN_DIR "${NEO_DXC_NATIVE_DIR}/bin/${NEO_DXC_ARCH}")
set(NEO_DXC_LIB_DIR "${NEO_DXC_NATIVE_DIR}/lib/${NEO_DXC_ARCH}")

add_library(dxcompiler SHARED IMPORTED GLOBAL)
set_target_properties(dxcompiler PROPERTIES
    IMPORTED_IMPLIB "${NEO_DXC_LIB_DIR}/dxcompiler.lib"
    IMPORTED_LOCATION "${NEO_DXC_BIN_DIR}/dxcompiler.dll"
    INTERFACE_INCLUDE_DIRECTORIES "${NEO_DXC_NATIVE_DIR}/include"
)

add_library(imgui STATIC
    third_party/imgui/imgui.cpp
    third_party/imgui/imgui_draw.cpp
    third_party/imgui/imgui_tables.cpp
    third_party/imgui/imgui_widgets.cpp
    third_party/imgui/imgui_demo.cpp
    third_party/imgui/backends/imgui_impl_sdl3.cpp
    third_party/imgui/backends/imgui_impl_dx12.cpp
)

target_include_directories(imgui PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui/backends
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/SDL3/include
)

target_compile_definitions(imgui PUBLIC
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if (MSVC)
    target_compile_options(imgui PRIVATE
        /W4
        /permissive-
        /EHsc
        /utf-8
    )
endif()

target_link_libraries(imgui PUBLIC
    SDL3::SDL3-static
    d3d12
    dxgi
    dxcompiler
)

add_subdirectory(third_party/JoltPhysics/Build _EXCLUDE_FROM_ALL)

set(NEO_ENGINE_FRONTEND_SOURCES
    src/EngineApp.cpp
    src/assets/MeshImporter.cpp
    src/engine/common/EngineAppAssets.cpp
    src/engine/common/EngineAppCommon.cpp
    src/engine/common/ProjectSettings.cpp
    src/engine/rendering/MaterialShaderAssembly.cpp
    src/engine/rendering/PostProcessVolume.cpp
    src/engine/rendering/ProceduralMesh.cpp
    src/engine/rendering/RendererAssetPaths.cpp
    src/engine/rendering/SmaaShaderConfig.cpp
    src/engine/physics/KinematicCharacterController.cpp
    src/engine/voxel/VoxelWorld.cpp
    src/engine/voxel/VoxelGameModule.cpp
    src/core/Platform.cpp
    src/core/Log.cpp
    src/core/Memory.cpp
    src/core/JobSystem.cpp
    src/core/Profiler.cpp
    src/core/FramePipeline.cpp
    src/core/Assets.cpp
    src/core/TaskGraph.cpp
    src/core/Project.cpp
    third_party/ImGuizmo/ImGuizmo.cpp
)

function(neo_configure_frontend target_name entry_source)
    add_executable(${target_name} WIN32
        ${entry_source}
        ${NEO_ENGINE_FRONTEND_SOURCES}
    )

    target_sources(${target_name} PRIVATE
        "third_party/imgui/misc/cpp/imgui_stdlib.cpp"
    )

    target_include_directories(${target_name} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/entt/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ImGuizmo"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui/misc/cpp"
    )

    target_compile_definitions(${target_name} PRIVATE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        IMGUI_DEFINE_MATH_OPERATORS
    )

    if (MSVC)
        target_compile_options(${target_name} PRIVATE
            /MP
            /W4
            /permissive-
            /Zc:preprocessor
            /EHsc
            /utf-8
        )
    endif()

    target_precompile_headers(${target_name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/NeoEnginePch.h")

    target_link_libraries(${target_name} PRIVATE
        imgui
        SDL3::SDL3-static
        Jolt
        assimp
        d3d12
        dxgi
        dxcompiler
        dxguid
        user32
        gdi32
        shell32
        ole32
        winmm
        windowscodecs
    )

    add_custom_command(TARGET ${target_name} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${NEO_DXC_BIN_DIR}/dxcompiler.dll"
            "${NEO_DXC_BIN_DIR}/dxil.dll"
            "$<TARGET_FILE_DIR:${target_name}>"
        COMMENT "Copying DXC runtime and DXIL signing DLLs"
    )

endfunction()

neo_configure_frontend(NeoEngine src/editor_main.cpp)
neo_configure_frontend(NeoLauncher src/launcher_main.cpp)

add_executable(NeoProjectHost WIN32
    src/project_main.cpp
    src/core/Log.cpp
    src/core/Platform.cpp
    src/core/Project.cpp
)

target_include_directories(NeoProjectHost PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_definitions(NeoProjectHost PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if (MSVC)
    target_compile_options(NeoProjectHost PRIVATE
        /MP
        /W4
        /permissive-
        /Zc:preprocessor
        /EHsc
        /utf-8
    )
endif()

target_link_libraries(NeoProjectHost PRIVATE
    SDL3::SDL3-static
    user32
    shell32
)

add_executable(NeoVoxelTests
    src/tests/VoxelEngineTests.cpp
    src/engine/rendering/ProceduralMesh.cpp
    src/engine/physics/KinematicCharacterController.cpp
    src/engine/voxel/VoxelWorld.cpp
    src/core/Log.cpp
    src/core/Platform.cpp
    src/core/JobSystem.cpp
    src/core/Memory.cpp
)

target_include_directories(NeoVoxelTests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_definitions(NeoVoxelTests PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if (MSVC)
    target_compile_options(NeoVoxelTests PRIVATE
        /MP
        /W4
        /permissive-
        /Zc:preprocessor
        /EHsc
        /utf-8
    )
endif()

target_link_libraries(NeoVoxelTests PRIVATE
    Jolt
    d3d12
    dxgi
    user32
    shell32
)

add_dependencies(NeoEngine NeoLauncher NeoProjectHost NeoVoxelTests)
add_dependencies(NeoLauncher NeoProjectHost)

set_source_files_properties(
    src/editor_main.cpp
    src/launcher_main.cpp
    src/project_main.cpp
    src/assets/MeshImporter.cpp
    src/engine/rendering/ProceduralMesh.cpp
    src/engine/physics/KinematicCharacterController.cpp
    src/engine/voxel/VoxelWorld.cpp
    src/engine/voxel/VoxelGameModule.cpp
    src/tests/VoxelEngineTests.cpp
    src/core/Platform.cpp
    src/core/Log.cpp
    src/core/Memory.cpp
    src/core/JobSystem.cpp
    src/core/Profiler.cpp
    src/core/FramePipeline.cpp
    src/core/Assets.cpp
    src/core/TaskGraph.cpp
    src/core/Project.cpp
    third_party/ImGuizmo/ImGuizmo.cpp
    "third_party/imgui/misc/cpp/imgui_stdlib.cpp"
    PROPERTIES
        SKIP_PRECOMPILE_HEADERS ON
)

set(CMAKE_VS_STARTUP_PROJECT NeoLauncher)
