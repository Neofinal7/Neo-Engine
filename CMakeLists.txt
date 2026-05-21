cmake_minimum_required(VERSION 3.24)

project(NeoEngine VERSION 0.1.0 LANGUAGES CXX)

include(FetchContent)

option(NEO_UNITY_BUILD "Build NeoEngine sources with CMake unity batches for faster full rebuilds." OFF)
set(NEO_UNITY_BUILD_BATCH_SIZE 8 CACHE STRING "Number of source files per NeoEngine unity translation unit.")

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

set(FFX_API_BACKEND DX12_X64 CACHE STRING "" FORCE)
set(FFX_SSSR ON CACHE BOOL "" FORCE)
set(FFX_DENOISER ON CACHE BOOL "" FORCE)
set(FFX_ALL OFF CACHE BOOL "" FORCE)
set(FFX_FSR1 OFF CACHE BOOL "" FORCE)
set(FFX_FSR2 OFF CACHE BOOL "" FORCE)
set(FFX_FSR3 OFF CACHE BOOL "" FORCE)
set(FFX_FSR3UPSCALER OFF CACHE BOOL "" FORCE)
set(FFX_FI OFF CACHE BOOL "" FORCE)
set(FFX_OF OFF CACHE BOOL "" FORCE)
set(FFX_SPD OFF CACHE BOOL "" FORCE)
set(FFX_CACAO OFF CACHE BOOL "" FORCE)
set(FFX_LPM OFF CACHE BOOL "" FORCE)
set(FFX_BLUR OFF CACHE BOOL "" FORCE)
set(FFX_VRS OFF CACHE BOOL "" FORCE)
set(FFX_CAS OFF CACHE BOOL "" FORCE)
set(FFX_DOF OFF CACHE BOOL "" FORCE)
set(FFX_LENS OFF CACHE BOOL "" FORCE)
set(FFX_PARALLEL_SORT OFF CACHE BOOL "" FORCE)
set(FFX_CLASSIFIER OFF CACHE BOOL "" FORCE)
set(FFX_BREADCRUMBS OFF CACHE BOOL "" FORCE)
set(FFX_BRIXELIZER OFF CACHE BOOL "" FORCE)
set(FFX_BRIXELIZER_GI OFF CACHE BOOL "" FORCE)
set(FFX_BUILD_AS_DLL OFF CACHE BOOL "" FORCE)
set(FFX_AUTO_COMPILE_SHADERS ON CACHE BOOL "" FORCE)

set(MATERIALX_BUILD_PYTHON OFF CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_VIEWER OFF CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_GRAPH_EDITOR OFF CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_BENCHMARK_TESTS OFF CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_JS OFF CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_OIIO OFF CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_OCIO OFF CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_GEN_GLSL ON CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_GEN_OSL OFF CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_GEN_MDL OFF CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_GEN_MSL OFF CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_GEN_SLANG OFF CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_RENDER ON CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_RENDER_PLATFORMS ON CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_DATA_LIBRARY OFF CACHE BOOL "" FORCE)
set(MATERIALX_BUILD_MONOLITHIC OFF CACHE BOOL "" FORCE)
set(MATERIALX_INSTALL_RESOURCES OFF CACHE BOOL "" FORCE)
set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
set(DEAR_IMGUI_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGui" CACHE STRING "Path to Dear ImGui" FORCE)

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
    third_party/imgui/backends/imgui_impl_win32.cpp
    third_party/imgui/backends/imgui_impl_dx12.cpp
)

target_include_directories(imgui PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui/backends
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
    d3d12
    dxgi
    dxcompiler
)

add_subdirectory(third_party/JoltPhysics/Build _EXCLUDE_FROM_ALL)
add_subdirectory(third_party/MaterialX _EXCLUDE_FROM_ALL_MaterialX)
set(NEO_FIDELITYFX_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/rendering/FidelityFX-SDK/sdk")

set(NEO_WINPIX_EVENT_RUNTIME_VERSION "1.0.240308001")
set(NEO_WINPIX_EVENT_RUNTIME_HASH "SHA256=726ACC93D6968E2146261A1E415521747D50AD69894C2B42B5D0D4C29FD66EC4")
set(NEO_WINPIX_EVENT_RUNTIME_DIR "${NEO_FIDELITYFX_SDK_DIR}/libs/pix/bin/x64")
set(NEO_WINPIX_EVENT_RUNTIME_DLL "${NEO_WINPIX_EVENT_RUNTIME_DIR}/WinPixEventRuntime.dll")
set(NEO_WINPIX_EVENT_RUNTIME_LIB "${NEO_WINPIX_EVENT_RUNTIME_DIR}/WinPixEventRuntime.lib")

if (NOT EXISTS "${NEO_WINPIX_EVENT_RUNTIME_DLL}" OR NOT EXISTS "${NEO_WINPIX_EVENT_RUNTIME_LIB}")
    set(NEO_WINPIX_EVENT_RUNTIME_PACKAGE "${CMAKE_BINARY_DIR}/_deps/WinPixEventRuntime.${NEO_WINPIX_EVENT_RUNTIME_VERSION}.nupkg")
    set(NEO_WINPIX_EVENT_RUNTIME_EXTRACT_DIR "${CMAKE_BINARY_DIR}/_deps/WinPixEventRuntime.${NEO_WINPIX_EVENT_RUNTIME_VERSION}")

    message(STATUS "Restoring WinPixEventRuntime ${NEO_WINPIX_EVENT_RUNTIME_VERSION} for FidelityFX SDK")
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/_deps")
    file(DOWNLOAD
        "https://www.nuget.org/api/v2/package/WinPixEventRuntime/${NEO_WINPIX_EVENT_RUNTIME_VERSION}"
        "${NEO_WINPIX_EVENT_RUNTIME_PACKAGE}"
        EXPECTED_HASH "${NEO_WINPIX_EVENT_RUNTIME_HASH}"
        TLS_VERIFY ON
        STATUS NEO_WINPIX_EVENT_RUNTIME_DOWNLOAD_STATUS
    )
    list(GET NEO_WINPIX_EVENT_RUNTIME_DOWNLOAD_STATUS 0 NEO_WINPIX_EVENT_RUNTIME_DOWNLOAD_CODE)
    if (NOT NEO_WINPIX_EVENT_RUNTIME_DOWNLOAD_CODE EQUAL 0)
        list(GET NEO_WINPIX_EVENT_RUNTIME_DOWNLOAD_STATUS 1 NEO_WINPIX_EVENT_RUNTIME_DOWNLOAD_MESSAGE)
        message(FATAL_ERROR
            "Failed to download WinPixEventRuntime ${NEO_WINPIX_EVENT_RUNTIME_VERSION}: "
            "${NEO_WINPIX_EVENT_RUNTIME_DOWNLOAD_MESSAGE}. "
            "Download it from https://www.nuget.org/packages/WinPixEventRuntime/${NEO_WINPIX_EVENT_RUNTIME_VERSION}, "
            "extract bin/x64/WinPixEventRuntime.dll and WinPixEventRuntime.lib, and place them in "
            "${NEO_WINPIX_EVENT_RUNTIME_DIR}."
        )
    endif()

    file(REMOVE_RECURSE "${NEO_WINPIX_EVENT_RUNTIME_EXTRACT_DIR}")
    file(MAKE_DIRECTORY "${NEO_WINPIX_EVENT_RUNTIME_EXTRACT_DIR}" "${NEO_WINPIX_EVENT_RUNTIME_DIR}")
    file(ARCHIVE_EXTRACT INPUT "${NEO_WINPIX_EVENT_RUNTIME_PACKAGE}" DESTINATION "${NEO_WINPIX_EVENT_RUNTIME_EXTRACT_DIR}")
    file(COPY
        "${NEO_WINPIX_EVENT_RUNTIME_EXTRACT_DIR}/bin/x64/WinPixEventRuntime.dll"
        "${NEO_WINPIX_EVENT_RUNTIME_EXTRACT_DIR}/bin/x64/WinPixEventRuntime.lib"
        DESTINATION "${NEO_WINPIX_EVENT_RUNTIME_DIR}"
    )
endif()

add_subdirectory("${NEO_FIDELITYFX_SDK_DIR}" _EXCLUDE_FROM_ALL_FidelityFX)

add_executable(NeoEngine WIN32
    src/EngineApp.cpp
    src/main.cpp
    src/assets/MeshImporter.cpp
    src/engine/common/EngineAppAssets.cpp
    src/engine/common/EngineAppCommon.cpp
    src/engine/common/ProjectSettings.cpp
    src/engine/rendering/MaterialShaderAssembly.cpp
    src/engine/rendering/PostProcessVolume.cpp
    src/engine/rendering/RendererAssetPaths.cpp
    src/engine/rendering/SmaaShaderConfig.cpp
    src/core/Platform.cpp
    src/core/Memory.cpp
    src/core/JobSystem.cpp
    src/core/Profiler.cpp
    src/core/FramePipeline.cpp
    src/core/Assets.cpp
    src/core/TaskGraph.cpp
    src/core/Project.cpp
    third_party/ImGuizmo/ImGuizmo.cpp
)

target_sources(NeoEngine PRIVATE
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/Graph.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/Layout.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/UiNode.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/FileDialog.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/RenderView.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/MaterialXGraphEditorSession.cpp"
    "third_party/imgui/misc/cpp/imgui_stdlib.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGuiNodeEditor/crude_json.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGuiNodeEditor/imgui_canvas.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGuiNodeEditor/imgui_node_editor.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGuiNodeEditor/imgui_node_editor_api.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGuiNodeEditor/examples/blueprints-example/utilities/drawing.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGuiNodeEditor/examples/blueprints-example/utilities/widgets.cpp"
)

target_include_directories(NeoEngine PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ImGuizmo"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui/misc/cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/rendering/MaterialX implementation"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGuiNodeEditor"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGuiNodeEditor/examples/blueprints-example/utilities"
)

target_compile_definitions(NeoEngine PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    IMGUI_DEFINE_MATH_OPERATORS
)

if (MSVC)
    target_compile_options(NeoEngine PRIVATE
        /MP
        /W4
        /permissive-
        /EHsc
        /utf-8
    )
endif()

set_target_properties(NeoEngine PROPERTIES
    UNITY_BUILD ${NEO_UNITY_BUILD}
    UNITY_BUILD_BATCH_SIZE ${NEO_UNITY_BUILD_BATCH_SIZE}
)

target_precompile_headers(NeoEngine PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/NeoEnginePch.h")

set_source_files_properties(
    src/main.cpp
    src/assets/MeshImporter.cpp
    src/core/Platform.cpp
    src/core/Memory.cpp
    src/core/JobSystem.cpp
    src/core/Profiler.cpp
    src/core/FramePipeline.cpp
    src/core/Assets.cpp
    src/core/TaskGraph.cpp
    src/core/Project.cpp
    third_party/ImGuizmo/ImGuizmo.cpp
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/Graph.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/Layout.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/UiNode.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/FileDialog.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/RenderView.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/MaterialXGraphEditorSession.cpp"
    "third_party/imgui/misc/cpp/imgui_stdlib.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGuiNodeEditor/crude_json.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGuiNodeEditor/imgui_canvas.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGuiNodeEditor/imgui_node_editor.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGuiNodeEditor/imgui_node_editor_api.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGuiNodeEditor/examples/blueprints-example/utilities/drawing.cpp"
    "src/engine/rendering/MaterialX implementation/MaterialXGraphEditor/External/ImGuiNodeEditor/examples/blueprints-example/utilities/widgets.cpp"
    PROPERTIES
        SKIP_PRECOMPILE_HEADERS ON
        SKIP_UNITY_BUILD_INCLUSION ON
)

target_link_libraries(NeoEngine PRIVATE
    imgui
    Jolt
    assimp
    MaterialXCore
    MaterialXFormat
    MaterialXGenShader
    MaterialXGenGlsl
    MaterialXRender
    MaterialXRenderGlsl
    ffx_sssr_x64
    ffx_denoiser_x64
    ffx_backend_dx12_x64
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

add_custom_command(TARGET NeoEngine POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${NEO_DXC_BIN_DIR}/dxcompiler.dll"
        "${NEO_DXC_BIN_DIR}/dxil.dll"
        "$<TARGET_FILE_DIR:NeoEngine>"
    COMMENT "Copying DXC runtime and DXIL signing DLLs"
)

add_custom_command(TARGET NeoEngine POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${NEO_FIDELITYFX_SDK_DIR}/libs/pix/bin/x64/WinPixEventRuntime.dll"
        "$<TARGET_FILE_DIR:NeoEngine>"
    COMMENT "Copying FidelityFX PIX runtime dependency"
)

set(CMAKE_VS_STARTUP_PROJECT NeoEngine)
