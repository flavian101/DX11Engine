cmake_minimum_required(VERSION 3.21)

project(SomniumEngine)

if(NOT WIN32)
    message(FATAL_ERROR "Somnium Engine needs Windows: the renderer is Direct3D 11 and the window is Win32.")
endif()
if(MSVC)
    enable_language(RC)     # engine.rc: the window icon, compiled into the applications
endif()

# Enable folders in Visual Studio
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# The C++ standard, for every target
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Static libraries by default
set(BUILD_SHARED_LIBS OFF)

# Compile several files of a target at once (Visual Studio's generator does not do this by itself)
add_compile_options("$<$<CXX_COMPILER_ID:MSVC>:/MP>")

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# ---- options -----------------------------------------------------------------------------------------------------------
# Engine tests (no GPU needed):  cmake -DDXENGINE_BUILD_TESTS=ON ..  then  ctest --output-on-failure
option(DXENGINE_BUILD_TESTS "Build the engine tests" OFF)
# One precompiled header (dxpch.h: the Windows, D3D11 and standard headers) for the engine and the editor library.
# Turn it off to compile every file on its own (slower, but nothing is hidden by the header).
option(DXENGINE_USE_PCH "Use a precompiled header for the engine and the editor library" ON)

# ---- folders that more than one target needs: they are named once, here -------------------------------------------------
set(DXENGINE_SHADER_DIR         "${CMAKE_CURRENT_SOURCE_DIR}/DXEngine/assets/shaders")      # the HLSL every application ships
set(DXENGINE_ENGINE_ROOT        "${CMAKE_CURRENT_SOURCE_DIR}/DXEngine")                     # the engine root of the source tree (EngineRoot)
set(DXENGINE_CONTENT_DIR        "${CMAKE_CURRENT_SOURCE_DIR}/DXEngine/assets/content")      # what the engine itself names ("engine:..."): small
# The sample project (models, textures and scenes: a folder with a .dxproject file) lives OUTSIDE the repository. Optional: when it is
# set, the tests that load sample models use it; the editor opens any project with File > Open Project either way.
set(DXENGINE_SAMPLES_DIR "" CACHE PATH "The sample project folder (outside the repository), for the tests that load its models")
set(DXENGINE_PCH_HEADER         "${CMAKE_CURRENT_SOURCE_DIR}/DXEngine/src/dxpch.h")
set(DXENGINE_RESOURCE_SCRIPT    "${CMAKE_CURRENT_SOURCE_DIR}/DXEngine/src/platform/windows/engine.rc")

include(DevelopmentConfig) # Debug, Development, Release; dx_dynamic_debugging()
include(DXEngineHelpers)   # dx_stage_directory(), dx_enable_pch(), dx_embed_windows_resources(), dx_utf8_names()
include(ProjectCode)       # dx_add_projects(): an editor and a game for each project that has code of its own
include(ThirdParty)        # assimp, meshoptimizer, ImGui, ImGuizmo, the header-only libraries

# The engine, the editor (library + application), a minimal game, the tests
add_subdirectory(DXEngine)
add_subdirectory(Editor)
add_subdirectory(Game)
dx_add_projects()

if(DXENGINE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
