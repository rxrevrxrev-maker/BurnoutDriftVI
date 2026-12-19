cmake_minimum_required(VERSION 3.20)
project(BurnoutDriftVI VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Link MSVC CRT statically (/MT) so the DLL runs on any Windows 10/11 PC
# with no external Visual C++ Redistributable required.
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# Shared pure physics & config library (also used by unit tests)
add_library(burnout_core STATIC
    src/config.cpp
    src/drift_physics.cpp
)
target_include_directories(burnout_core PUBLIC src)
if(MSVC)
    target_compile_options(burnout_core PRIVATE /W4 /O2 /permissive- /utf-8 /EHsc)
endif()

# Dear ImGui v1.91.9b (DX11 + Win32 backends)
set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
add_library(imgui STATIC
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_win32.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_dx11.cpp"
)
target_include_directories(imgui PUBLIC "${IMGUI_DIR}" "${IMGUI_DIR}/backends")
if(MSVC)
    target_compile_options(imgui PRIVATE /O2 /utf-8 /EHsc)
endif()

# Main injectable mod DLL (drop directly into VODKA\mods\)
add_library(BurnoutDriftVI SHARED
    src/dllmain.cpp
    src/memory.cpp
    src/game_hooks.cpp
    src/overlay.cpp
)
target_include_directories(BurnoutDriftVI PRIVATE src)
target_compile_definitions(BurnoutDriftVI PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
)
target_link_libraries(BurnoutDriftVI PRIVATE
    burnout_core
    imgui
    d3d11
    dxgi
    dwmapi
    user32
    gdi32
    shell32
)
if(MSVC)
    target_compile_options(BurnoutDriftVI PRIVATE /W4 /O2 /permissive- /utf-8 /EHa)
endif()
set_target_properties(BurnoutDriftVI PROPERTIES
    OUTPUT_NAME "BurnoutDriftVI"
    PREFIX ""
    SUFFIX ".dll"
)

# Standalone unit tests
enable_testing()
add_executable(drift_physics_tests
    tests/drift_physics_tests.cpp
)
target_link_libraries(drift_physics_tests PRIVATE burnout_core)
if(MSVC)
    target_compile_options(drift_physics_tests PRIVATE /W4 /O2 /permissive- /utf-8 /EHsc)
endif()
add_test(NAME drift_physics_tests COMMAND drift_physics_tests)
