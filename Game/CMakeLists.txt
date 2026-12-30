# A minimal game on the engine: links DXEngineCore only, so it carries no ImGui, no ImGuizmo and no editor code. It exists
# to keep that true (if the core grows a dependency on the editor, this target stops linking) and as the smallest example
# of an application: one Application subclass, one Layer. It plays a scene made in the editor (game.json says which).

# What every Game.exe consists of, compiled once for all of them: a project's own differs only in the game's code.
add_library(DXEngineGameProgram OBJECT "${CMAKE_CURRENT_SOURCE_DIR}/src/GameApp.cpp")
target_link_libraries(DXEngineGameProgram PUBLIC DXEngineCore)
dx_dynamic_debugging(DXEngineGameProgram)
set_target_properties(DXEngineGameProgram PROPERTIES FOLDER "Game")

# dx_add_game_program(<target> [<code>])
#
# The one recipe for a Game.exe: the engine's own below, and a project's, with the game's own code in it (cmake/ProjectCode.cmake). <code> is the
# object library that has RegisterGameCode (game/GameCode.h); without it the program has the empty one.
function(dx_add_game_program target)
    add_executable(${target})
    target_link_libraries(${target} PRIVATE DXEngineGameProgram)
    if(ARGC GREATER 1)
        target_link_libraries(${target} PRIVATE ${ARGV1})
    else()
        target_sources(${target} PRIVATE "${CMAKE_SOURCE_DIR}/Game/src/NoGameCode.cpp")
    endif()

    target_link_libraries(${target} PRIVATE DXEngineCore)
    dx_embed_windows_resources(${target})
    dx_utf8_names(${target})
    dx_dynamic_debugging(${target})
    dx_windows_application(${target})

    # The engine finds its shaders at assets/shaders under the project root: the nearest folder above the exe (or the working
    # directory) that has assets/shaders (app/Main.h). Copy just the shaders next to the exe, which makes the exe's folder the root.
    dx_stage_directory(${target} "${DXENGINE_SHADER_DIR}" assets/shaders)
    dx_stage_directory(${target} "${DXENGINE_CONTENT_DIR}" assets/content)
    dx_stage_directory(${target} "${DXENGINE_LICENSE_DIR}" licenses)

    set_target_properties(${target} PROPERTIES
        FOLDER "Game"
        VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:${target}>"
    )
endfunction()

dx_add_game_program(Game)

# What it plays when it is run from the build: the sample project (open samples/Forest in the editor to change it). A game that
# File > Build Game makes has its own game.json and takes only the exe from here.
add_custom_target(Game_stage_sample ALL
    COMMAND ${CMAKE_COMMAND} "-DFROM=${CMAKE_SOURCE_DIR}/samples/Forest" "-DTO=$<TARGET_FILE_DIR:Game>" -P "${CMAKE_SOURCE_DIR}/cmake/StageProject.cmake"
    COMMENT "Staging the sample project for Game")
add_dependencies(Game Game_stage_sample)
set_target_properties(Game_stage_sample PROPERTIES FOLDER "Staging")
