# DXEngineCore: the engine, one static library built from everything under src/.
#
# What a game links. No ImGui, no ImGuizmo, no file dialogs (those are the editor's: Editor/CMakeLists.txt), and no entry
# point (app/Main.h is a header the application includes).
#
# The sources are found by a glob, so adding, moving or deleting a file needs no list to be edited. CONFIGURE_DEPENDS makes
# the build re-check the folder, so a new file is picked up without re-running CMake by hand.
file(GLOB_RECURSE DXENGINE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
)

add_library(DXEngineCore STATIC ${DXENGINE_SOURCES})
add_library(DXEngine::Core ALIAS DXEngineCore)
add_library(DXEngine ALIAS DXEngineCore)       # the name applications that are not the editor used before

# The IDE shows the same folders as the disk
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}/src" PREFIX "src" FILES ${DXENGINE_SOURCES})

# src/ is the include root, so a header is reached as  #include "scene/Scene.h"
target_include_directories(DXEngineCore PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")

target_compile_definitions(DXEngineCore PUBLIC
    UNICODE
    _UNICODE
    _CRT_SECURE_NO_WARNINGS
    # <Windows.h> defines min and max as macros, which breaks std::min / std::max in any file that reaches it. dxpch.h used to
    # define this, but tests and anything else that skips the precompiled header include <d3d11.h> without it.
    NOMINMAX
    # The diagnostics under #ifdef DX_DEBUG (each mesh, material and bone of an import: the Console's "Verbose") are for whoever works on
    # the engine: not in Release.
    $<$<CONFIG:Debug,Development>:DX_DEBUG>
    $<$<NOT:$<CONFIG:Debug,Development>>:DX_RELEASE>
)

# assimp and meshoptimizer bring their own include folders; dx_vendor_headers is EnTT, stb and tinyexr (ThirdParty.cmake)
target_link_libraries(DXEngineCore
    PUBLIC
      dx_vendor_headers
      assimp
      meshoptimizer
)
# DDS files and BC compression, used only inside the engine (the texture cooker)
target_link_libraries(DXEngineCore PRIVATE DirectXTex)
# Collision and physics, used only inside src/physics
target_link_libraries(DXEngineCore PRIVATE Jolt)
# Sound files, mixing and the loudspeakers, used only inside src/audio
target_link_libraries(DXEngineCore PRIVATE miniaudio)

# The D3D11 backend and the texture loader need these. Visual Studio takes them from the #pragma comment(lib) lines in
# dxpch.h; naming them here makes every linker (and every target that links the core) get them.
if(WIN32)
    target_link_libraries(DXEngineCore PUBLIC d3d11 dxgi d3dcompiler dxguid ole32 dwmapi)
endif()

# Every component there is in one file: unoptimised, it has more sections than an ordinary .obj may (C1128).
if(MSVC)
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/src/game/BuiltinComponents.cpp" PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Debug>:/bigobj>")
endif()

dx_enable_pch(DXEngineCore)
dx_dynamic_debugging(DXEngineCore)
 
set_target_properties(DXEngineCore PROPERTIES FOLDER "Engine")
