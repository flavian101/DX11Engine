# A minimal game on the engine: links DXEngineCore only, so it carries no ImGui, no ImGuizmo and no editor code. It exists
# to keep that true (if the core grows a dependency on the editor, this target stops linking) and as the smallest example
# of an application: one Application subclass, one Layer (it walks through a generated forest: see ForestScene.cpp).

add_executable(Game
    src/GameApp.cpp
    src/ForestScene.cpp
    src/ForestScene.h
)

target_link_libraries(Game PRIVATE DXEngineCore)
dx_embed_windows_resources(Game)
dx_windows_application(Game)

# The engine finds its shaders at assets/shaders under the project root: the nearest folder above the exe (or the working
# directory) that has assets/shaders (app/Main.h). Copy just the shaders next to the exe, which makes the exe's folder the root.
dx_stage_directory(Game "${DXENGINE_SHADER_DIR}" assets/shaders)
dx_stage_directory(Game "${DXENGINE_CONTENT_DIR}" assets/content)

set_target_properties(Game PROPERTIES
    FOLDER "Game"
    VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:Game>"
)
