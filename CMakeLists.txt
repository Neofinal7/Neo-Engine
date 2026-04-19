cmake_minimum_required(VERSION 3.24)

project(NeoEngine VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE STRING "" FORCE)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DISTRIBUTION "${CMAKE_BINARY_DIR}/bin/Distribution")

set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(JPH_USE_DX12 OFF CACHE BOOL "" FORCE)
set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
set(JPH_USE_MTL OFF CACHE BOOL "" FORCE)
set(JPH_USE_CPU_COMPUTE OFF CACHE BOOL "" FORCE)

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
    d3dcompiler
)

add_subdirectory(third_party/JoltPhysics/Build EXCLUDE_FROM_ALL)

add_executable(NeoEngine WIN32
    src/EngineApp.cpp
    src/main.cpp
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

target_include_directories(NeoEngine PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/ImGuizmo
)

target_compile_definitions(NeoEngine PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if (MSVC)
    target_compile_options(NeoEngine PRIVATE
        /W4
        /permissive-
        /EHsc
        /utf-8
    )
endif()

set_property(TARGET imgui PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
set_property(TARGET imgui PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE)
set_property(TARGET NeoEngine PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
set_property(TARGET NeoEngine PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE)

target_link_libraries(NeoEngine PRIVATE
    imgui
    Jolt
    d3d12
    dxgi
    d3dcompiler
    dxguid
    user32
    gdi32
    shell32
    ole32
)

add_custom_command(TARGET NeoEngine POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:NeoEngine>
            ${CMAKE_CURRENT_SOURCE_DIR}/NeoEngine.exe
    COMMENT "Copying NeoEngine.exe to the repo root for quick launch"
)

set(CMAKE_VS_STARTUP_PROJECT NeoEngine)
