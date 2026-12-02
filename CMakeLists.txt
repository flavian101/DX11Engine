cmake_minimum_required(VERSION 3.20)

project(DX11Engine)

# Enable folders in Visual Studio
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# The C++ standard, for every target
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Static libraries by default
set(BUILD_SHARED_LIBS OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# Engine tests (no GPU needed):  cmake -DDXENGINE_BUILD_TESTS=ON ..  then  ctest --output-on-failure
option(DXENGINE_BUILD_TESTS "Build the engine tests" OFF)

# Folders that more than one target needs: they are named once, here.
set(DXENGINE_SHADER_DIR        "${CMAKE_CURRENT_SOURCE_DIR}/DXEngine/assets/shaders")   # the HLSL every application ships
set(DXENGINE_SAMPLE_ASSETS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Editor/assets")             # sample models and textures

include(DXEngineHelpers)   # dx_stage_directory()
include(ThirdParty)        # assimp, meshoptimizer, ImGui, ImGuizmo

# The engine, the editor (library + application), a minimal game, the tests
add_subdirectory(DXEngine)
add_subdirectory(Editor)
add_subdirectory(Game)

if(DXENGINE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
