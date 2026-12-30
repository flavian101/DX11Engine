# A minimal game on the engine: links DXEngineCore only, so it carries no ImGui, no ImGuizmo and no editor code. It exists
# to keep that true (if the core grows a dependency on the editor, this target stops linking) and as the smallest example
# of an application: one Application subclass, one Layer. It plays a scene made in the editor (game.json says which).

add_executable(Game
    src/GameApp.cpp
    src/NoGameCode.cpp
)

target_link_libraries(Game PRIVATE DXEngineCore)
dx_embed_windows_resources(Game)
dx_utf8_names(Game)
dx_dynamic_debugging(Game)
dx_windows_application(Game)

# The engine finds its shaders at assets/shaders under the project root: the nearest folder above the exe (or the working
# directory) that has assets/shaders (app/Main.h). Copy just the shaders next to the exe, which makes the exe's folder the root.
dx_stage_directory(Game "${DXENGINE_SHADER_DIR}" assets/shaders)
dx_stage_directory(Game "${DXENGINE_CONTENT_DIR}" assets/content)
dx_stage_directory(Game "${DXENGINE_LICENSE_DIR}" licenses)

# What it plays when it is run from the build: the sample project (open samples/Forest in the editor to change it). A game that
# File > Build Game makes has its own game.json and takes only the exe from here.
add_custom_target(Game_stage_sample ALL
    COMMAND ${CMAKE_COMMAND} "-DFROM=${CMAKE_SOURCE_DIR}/samples/Forest" "-DTO=$<TARGET_FILE_DIR:Game>" -P "${CMAKE_SOURCE_DIR}/cmake/StageProject.cmake"
    COMMENT "Staging the sample project for Game")
add_dependencies(Game Game_stage_sample)
set_target_properties(Game_stage_sample PROPERTIES FOLDER "Staging")

set_target_properties(Game PROPERTIES
    FOLDER "Game"
    VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:Game>"
)
