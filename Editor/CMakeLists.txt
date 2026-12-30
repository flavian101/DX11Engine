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
      shell32         # CommandLineToArgvW (ProjectStartup)
)

dx_enable_pch(DXEngineEditor)
dx_dynamic_debugging(DXEngineEditor)

# File > Build Game copies Game.exe: in the build tree it is the Game target's output (a shipped editor finds it next to itself)
target_compile_definitions(DXEngineEditor PRIVATE DX_GAME_EXE="$<TARGET_FILE:Game>")

set_target_properties(DXEngineEditor PROPERTIES FOLDER "Editor")

# ---- the application ----------------------------------------------------------------------------------------------------
add_executable(Editor
    src/EditorApp.cpp
    src/EditorLayer.cpp
    src/EditorLayer.h
    "${CMAKE_SOURCE_DIR}/Game/src/NoGameCode.cpp"
)

target_link_libraries(Editor PRIVATE DXEngineEditor)
add_dependencies(Editor Game)          # Build Game needs a current Game.exe
dx_embed_windows_resources(Editor)
dx_utf8_names(Editor)
dx_dynamic_debugging(Editor)
dx_windows_application(Editor)         # no console window: the Console panel and the log file have the messages

# Copy what the engine needs next to the executable (multi-config safe): its shaders and its own content, a few MB. That makes the
# exe's folder the engine root (EngineRoot). A game's content is in a PROJECT, a folder of its own that the editor opens (ProjectStartup).
dx_stage_directory(Editor "${DXENGINE_SHADER_DIR}"  assets/shaders)
dx_stage_directory(Editor "${DXENGINE_CONTENT_DIR}" assets/content)
dx_stage_directory(Editor "${DXENGINE_LICENSE_DIR}" licenses)           # Build Game copies them

set_target_properties(Editor PROPERTIES
    FOLDER "Editor"
    # Make the Visual Studio debugger use the exe folder as working directory
    VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:Editor>"
)
