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

target_compile_definitions(DXEngineCore PUBLIC
    UNICODE
    _UNICODE
    _CRT_SECURE_NO_WARNINGS
)

target_include_directories(DXEngineCore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    ${DXENGINE_VENDOR_DIR}/assimp/include
    ${DXENGINE_VENDOR_DIR}/stb
    ${DXENGINE_VENDOR_DIR}/tinyexr
    ${DXENGINE_VENDOR_DIR}/entt/src
)

target_link_libraries(DXEngineCore
    PUBLIC
      assimp
      meshoptimizer
)

# The D3D11 backend and the texture loader need these. Visual Studio takes them from the #pragma comment(lib) lines in
# dxpch.h; naming them here makes every linker (and every target that links the core) get them.
if(WIN32)
    target_link_libraries(DXEngineCore PUBLIC d3d11 dxgi d3dcompiler dxguid ole32)
endif()

set_target_properties(DXEngineCore PROPERTIES FOLDER "Engine")
