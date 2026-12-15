# The editor, in two targets:
#
#   DXEngineEditor  (library)      the panels, the editor logic and the ImGui layer: src/editor/. Links the core + ImGui +
#                                  ImGuizmo. The engine (DXEngineCore) never links this; the tests that exercise the editor do.
#   Editor          (application)  EditorApp.cpp + EditorLayer: the program you run.

# ---- the library --------------------------------------------------------------------------------------------------------
file(GLOB_RECURSE EDITOR_LIB_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/editor/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/editor/*.h"
)

add_library(DXEngineEditor STATIC ${EDITOR_LIB_SOURCES})
add_library(DXEngine::Editor ALIAS DXEngineEditor)
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}/src" PREFIX "src" FILES ${EDITOR_LIB_SOURCES})

# src/ is the include root, so the headers are reached as  #include "editor/EditorContext.h"
target_include_directories(DXEngineEditor PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")

target_link_libraries(DXEngineEditor
    PUBLIC
      DXEngineCore
      ImGui
      ImGuizmo
      comdlg32
)

dx_enable_pch(DXEngineEditor)

# File > Build Game copies Game.exe: in the build tree it is the Game target's output (a shipped editor finds it next to itself)
target_compile_definitions(DXEngineEditor PRIVATE DX_GAME_EXE="$<TARGET_FILE:Game>")

set_target_properties(DXEngineEditor PROPERTIES FOLDER "Editor")

# ---- the application ----------------------------------------------------------------------------------------------------
add_executable(Editor
    src/EditorApp.cpp
    src/EditorLayer.cpp
    src/EditorLayer.h
)

target_link_libraries(Editor PRIVATE DXEngineEditor)
add_dependencies(Editor Game)          # Build Game needs a current Game.exe
dx_embed_windows_resources(Editor)

# Copy what the editor needs next to the executable (multi-config safe): the engine's shaders and the sample assets (hundreds
# of MB of textures and models). The engine finds them from there: see dx_stage_directory.
dx_stage_directory(Editor "${DXENGINE_SHADER_DIR}"        assets/shaders)
dx_stage_directory(Editor "${DXENGINE_SAMPLE_ASSETS_DIR}" assets)

set_target_properties(Editor PROPERTIES
    FOLDER "Editor"
    # Make the Visual Studio debugger use the exe folder as working directory
    VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:Editor>"
)
