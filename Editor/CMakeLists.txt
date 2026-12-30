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

# Which editor and which Game.exe belong to which project (cmake/ProjectCode.cmake writes the list, editor/ProjectPrograms.h reads it). An editor that
# was copied elsewhere has none and finds its Game.exe next to itself.
target_compile_definitions(DXEngineEditor PRIVATE DX_PROGRAM_LIST="${DXENGINE_PROGRAM_LIST}")

set_target_properties(DXEngineEditor PROPERTIES FOLDER "Editor")

# ---- the application ----------------------------------------------------------------------------------------------------
# What every Editor.exe consists of, compiled once for all of them: a project's own differs only in the game's code.
add_library(DXEngineEditorProgram OBJECT
    "${CMAKE_CURRENT_SOURCE_DIR}/src/EditorApp.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/EditorLayer.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/EditorLayer.h"
)
target_link_libraries(DXEngineEditorProgram PUBLIC DXEngineEditor)
dx_dynamic_debugging(DXEngineEditorProgram)
set_target_properties(DXEngineEditorProgram PROPERTIES FOLDER "Editor")

# dx_add_editor_program(<target> <game> [<code>])
#
# The one recipe for an Editor.exe: the engine's own below, and a project's, with the game's own code in it (cmake/ProjectCode.cmake). <game>: the
# Game.exe that is built along with it. <code>: the object library that has RegisterGameCode (game/GameCode.h); without it the program has the
# empty one.
function(dx_add_editor_program target game)
    add_executable(${target})
    target_link_libraries(${target} PRIVATE DXEngineEditorProgram)
    if(ARGC GREATER 2)
        target_link_libraries(${target} PRIVATE ${ARGV2})
    else()
        target_sources(${target} PRIVATE "${CMAKE_SOURCE_DIR}/Game/src/NoGameCode.cpp")
    endif()

    target_link_libraries(${target} PRIVATE DXEngineEditor)
    add_dependencies(${target} ${game})      # Build Game needs a current Game.exe
    dx_embed_windows_resources(${target})
    dx_utf8_names(${target})
    dx_dynamic_debugging(${target})
    dx_windows_application(${target})        # no console window: the Console panel and the log file have the messages

    set_target_properties(${target} PROPERTIES
        FOLDER "Editor"
        # Make the Visual Studio debugger use the exe folder as working directory
        VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:${target}>"
    )
endfunction()

dx_add_editor_program(Editor Game)

# Copy what the engine needs next to the executable (multi-config safe): its shaders and its own content, a few MB. That makes the
# exe's folder the engine root (EngineRoot). A game's content is in a PROJECT, a folder of its own that the editor opens (ProjectStartup).
# (A project's editor lies beside its Game.exe, which brings them.)
dx_stage_directory(Editor "${DXENGINE_SHADER_DIR}"  assets/shaders)
dx_stage_directory(Editor "${DXENGINE_CONTENT_DIR}" assets/content)
dx_stage_directory(Editor "${DXENGINE_LICENSE_DIR}" licenses)           # Build Game copies them
