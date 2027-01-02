# Engine tests.
#
#   configure   cmake -S . -B build -DDXENGINE_BUILD_TESTS=ON
#   build       cmake --build build --config Release --target dx_tests        (every test; one test: --target scene_tests)
#   run         ctest --test-dir build -C Release --output-on-failure
#   subsets     ctest -L unit      the tests that need no GPU and no window: they run everywhere
#               ctest -L gpu       the tests that need a D3D11 device (they print SKIPPED, and pass, without one)
#
# One test = ONE source file = one executable named after the file. The folders under tests/ mirror the source tree
# (tests/renderer tests DXEngine/src/renderer, ...); they only organize the files: the executable is called scene_tests, not
# scene/scene_tests.
#
# Every test is linked against DXEngineCore (the engine as a static library, see DXEngine/CMakeLists.txt); the ones that
# exercise the editor say EDITOR and link DXEngineEditor, which brings the core + ImGui.
# No engine source is listed here: a linker takes from a static library only the files a test actually reaches, so a test
# that needs just Scene and Mesh pulls in just those, and adding or moving an engine file touches no test target.
# What the core brings to every test: the include paths and the libraries (assimp, meshoptimizer, the D3D11 libraries).
# The core has no ImGui: that is the editor library's.

set(DXENGINE_TEST_DATA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/data")     # small files the tests read (OpenEXR samples, ...)

# dx_add_test(<folder>/<name> [EDITOR] [GPU])
#
#   <folder>/<name>  the source file without .cpp, relative to this folder. <name> becomes the executable and the test.
#   EDITOR           link the editor library (panels, selection, undo, ImGui) instead of the engine alone.
#   GPU              needs a real D3D11 device: labelled 'gpu', run by hand after touching src/RHI, the profiler or the importer.
#
# Every test is told where the shared files are, so a test needs no per-test definitions:
#   DX_TEST_DATA_DIR  tests/data      SHADER_DIR  the HLSL      DX_ENGINE_ROOT  DXEngine (assets/shaders, assets/content)
#   DX_SAMPLES_DIR    the sample project (DXENGINE_SAMPLES_DIR, outside the repository; "" = none: the tests that use it skip)
function(dx_add_test path)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "EDITOR;GPU" "" "")
    get_filename_component(name  "${path}" NAME)
    get_filename_component(group "${path}" DIRECTORY)

    add_executable(${name} "${path}.cpp")
    dx_utf8_names(${name})
    if(ARG_EDITOR)
        target_link_libraries(${name} PRIVATE DXEngineEditor)
    else()
        target_link_libraries(${name} PRIVATE DXEngineCore)
    endif()
    target_compile_definitions(${name} PRIVATE
        DX_TEST_DATA_DIR="${DXENGINE_TEST_DATA_DIR}"
        DX_SAMPLES_DIR="${DXENGINE_SAMPLES_DIR}"
        DX_ENGINE_ROOT="${DXENGINE_ENGINE_ROOT}"
        SHADER_DIR="${DXENGINE_SHADER_DIR}/")
    set_target_properties(${name} PROPERTIES FOLDER "Tests/${group}")

    add_test(NAME ${name} COMMAND ${name})
    if(ARG_GPU)
        set_tests_properties(${name} PROPERTIES LABELS gpu)
    else()
        set_tests_properties(${name} PROPERTIES LABELS unit)
    endif()
    set_tests_properties(${name} PROPERTIES TIMEOUT 120)      # a hung test fails after two minutes instead of blocking ctest

    set_property(GLOBAL APPEND PROPERTY DXENGINE_ALL_TESTS ${name})
endfunction()

# ---- no GPU, no window --------------------------------------------------------------------------------------------------
dx_add_test(physics/physics_world_tests)        # solid bodies: rays, the ground as it is drawn, characters on steps, slopes, lifts and over borders
dx_add_test(physics/physics_layers_tests)       # who meets whom: the table and its file, every pair of kinds, rays that ask some layers, a scene that names them
dx_add_test(physics/falling_tests)              # what falls and is pushed: any frame rate, stacks, rolling, lifts, a character that pushes
dx_add_test(physics/rigid_body_tests)           # entities that fall: under parents, of several parts, on lifts, on plates, down a hill
dx_add_test(physics/drop_to_rest_tests)         # things of a scene fall, tumble and stay where they come to rest
dx_add_test(physics/scene_physics_tests)        # what is solid in a scene: Colliders, terrain and its holes, a staircase of stones, a cave, lifts
dx_add_test(physics/convex_pieces_tests)       # a model cut into tight pieces that follow it (a table, a statue, a ring), and what falls because of it
dx_add_test(physics/collider_detail_tests)     # how closely a Collider follows its model: fewer triangles within a distance, more wraps, what a shape costs
dx_add_test(physics/characters_meet_tests)      # characters among themselves: rays find them when asked, two whose layers meet stop each other, a crowd, one put into another
dx_add_test(physics/contact_tests)             # what hit what, and how hard: once for each blow, at any frame rate, asleep, removed, characters, in a scene
dx_add_test(physics/collision_benchmark)       # not a test: what being solid costs each model of a scene, and how closely each way follows it (collision_benchmark <scene> <project root>)
dx_add_test(physics/scatter_physics_tests)      # what a Scatter places as something solid: trunks, hulls, only near somebody, kept while nothing changes
dx_add_test(game/contact_events_tests)         # what happens by itself on a blow: from how fast on, by whom, how often, how loud, where; each thing it can do
dx_add_test(game/layers_in_game_tests)          # the project's physics layers in a game: asked at every start; Triggers, camera, sounds and particles go by them
dx_add_test(game/trigger_tests)                 # who enters and leaves an area, and a door that opens for them
dx_add_test(game/scene_changer_tests)           # Scene doors: walking into one, the fade, the other scene, the arrival, and back
dx_add_test(ui/text_tests)                      # text without a device: a font file, its letters as distance fields, lines, words that go on in the next one
dx_add_test(ui/screen_tests)                    # what a game has on its screen: places, bars, times and Triggers, menus and buttons, saved, copied, keyed
dx_add_test(game/screen_host_tests)            # the same in a window: keys and the mouse button as events, a menu holds the game, what its buttons ask for
dx_add_test(game/frame_rate_tests)              # the same game at 20 to 240 pictures a second: who jumps, runs, climbs or rides gets to the same place
dx_add_test(game/game_loop_tests)               # one frame, the same for Game.exe and Play: what comes after what, what a menu holds, to another scene, how it ends
dx_add_test(audio/sound_reader_tests)           # sound files: .wav .flac .mp3 .ogg, no sounds, without a gap, short ones in memory, long ones while they are heard
dx_add_test(audio/sound_mixer_tests)            # many sounds into one: exact numbers, pitch, left and right, no clicks, dull, echo, too loud. --time
dx_add_test(audio/sound_scene_tests)            # sounds in a scene, without loudspeakers: where, when, menus, scene doors, echo, walls, footsteps. --time
dx_add_test(game/game_code_tests EDITOR)        # a game's own code: tests/data/code_project built in, its components, its systems and their places, code that fails
dx_add_project_code(test_project_code "${DXENGINE_TEST_DATA_DIR}/code_project")      # (as a project's editor and game have it)
set_target_properties(test_project_code PROPERTIES FOLDER "Tests/game")
target_link_libraries(game_code_tests PRIVATE test_project_code)
dx_add_test(game/starter_code_tests)            # the code that a project begins with (Tools > Code > Add code to this project): it builds and does what it says
target_sources(starter_code_tests PRIVATE "${CMAKE_SOURCE_DIR}/cmake/templates/GameCode.cpp")
dx_add_test(game/window_tests)                  # the program's window: its size in real pixels, over the whole screen and back, Alt + Enter
dx_add_test(app/title_bar_frame_tests)        # a window without Windows' title bar: what is where, the picture up to the top, the buttons, the whole screen and back
dx_add_test(game/water_ripples_tests)           # who makes rings in water: characters, Rigid Bodies, disturbers, rain; any frame rate, banks, saved; --cost
dx_add_test(scene/scene_tests)                  # entities, hierarchy links, transforms (TransformSystem)
dx_add_test(scene/view_range_tests)             # places the game draws only from near: what is left out, by whom, saved and loaded
dx_add_test(scene/picking_tests)                # what a click selects: exact triangles, tight local boxes, culled faces, click tolerance
dx_add_test(scene/scene_serializer_tests)       # scene <-> text (JSON), with a fake asset bridge
dx_add_test(scene/prefab_tests)                 # prefabs: copies, their own changes, updating the file, reverting, prefabs in prefabs, undo, missing files
add_test(NAME prefab_tests_more_edits COMMAND prefab_tests --more-edits)       # the other half of its random edits
set_tests_properties(prefab_tests_more_edits PROPERTIES LABELS unit)
set_tests_properties(prefab_tests prefab_tests_more_edits PROPERTIES TIMEOUT 240)         # a minute and a half in Debug beside others
dx_add_test(scene/material_file_tests)          # material files: one for many objects, changes, undo, overrides, a model's material, bad files, other names
dx_add_test(scene/runtime_tests)                # what a component keeps while it runs stands beside it: made on demand, never saved, copied or undone
dx_add_test(scene/component_registry_tests)     # every component described once: what saving, loading and Duplicate walk
dx_add_test(scene/component_fields_tests)       # what a scene file says about each component of plain values, word for word (tests/data/components); --write makes the texts anew
dx_add_test(scene/missing_assets_tests)         # files a scene names: finding and replacing them, and keeping what could not be loaded
dx_add_test(scene/heightfield_tests)            # terrain height grid: layout, bilinear height, normals, seeded noise
dx_add_test(scene/terrain_tests)                # terrain settings -> ground: noise, 16-bit heightmaps (raw + PNG), limits, errors
dx_add_test(scene/terrain_chunks_tests)         # a height grid cut into chunks: every cell in one chunk, shared borders, tight height ranges
dx_add_test(scene/terrain_chunk_mesh_tests)     # one mesh per chunk: same vertices as the whole, identical shared borders, together the single mesh
dx_add_test(scene/terrain_sculpt_tests)         # sculpted terrain: tiled heights, revision store, .terrain file, brush maths, ground raycast, dirty chunks
dx_add_test(scene/terrain_edit_tests)           # the sculpt tools on a terrain entity: sculpted data, dirty chunks, revisions for undo, forking a duplicate
dx_add_test(scene/terrain_splat_tests)          # texture layers: tiled paint weights, the paint brush, the .terrain file with paint, per-stroke versions
dx_add_test(scene/terrain_hole_tests)           # cells cut out of the ground: meshes, picking, plants, undo versions, the .terrain file
dx_add_test(scene/cliffs_tests)                 # the rock of steep ground: no edge that shows, pieces that fit, only what changed made again, solid, saved
set_tests_properties(cliffs_tests PROPERTIES PROCESSORS 4 TIMEOUT 240)                  # (it makes its rock on every core there is)
dx_add_test(scene/terrain_query_tests)          # the ground of the whole scene: rays and heights over every terrain, any transform, holes
dx_add_test(scene/terrain_stitch_tests)        # terrains side by side: neighbours, closing the joins, the slope across them, sculpting over two
dx_add_test(scene/terrain_quadtree_tests)       # the GPU terrain's level of detail (CDLOD): every cell once, neighbours one level apart, no cracks
dx_add_test(scene/older_foliage_tests)          # what is still read of terrains' foliage: the plants in .terrain files, .dxfoliage files, scenes that name them
dx_add_test(scene/scatter_model_tests)           # an item drawn with a model file: stood on its foot, instanced draws, saved
dx_add_test(scene/scatter_selection_tests)       # many scattered things at once: which, move, turn, resize, remove, reapply, replace, fill, clear
dx_add_test(scene/scatter_tests)                 # things placed by rules on terrain and models: spacing, ids, rules, sculpting, areas, saving, undo, instanced draws
dx_add_test(scene/scatter_planted_tests)         # things planted in a Scatter: a terrain's older foliage becomes one, every plant where it was; editing, erasing, undo
dx_add_test(scene/terrain_layer_arrays_tests)   # terrain layers packed into two texture arrays: the slices, the masks, the key, resizing
dx_add_test(scene/terrain_rules_tests)          # layer rules from slope and height, applying them to the paint, saved with the scene
dx_add_test(scene/path_tests)                   # paths: the line, the ground shaped and painted along it and put back, plants that keep off it, saved; --cost
dx_add_test(scene/terrain_water_tests)          # seas and lakes cut to the ground, rivers carved and falling, saved with the scene
dx_add_test(scene/scene_index_tests)            # where the meshes of a scene are, in a tree: whatever happens to it, the same picture, shadows and clicks as walking over all
dx_add_test(scene/view_volume_tests)            # what a perspective and an orthographic camera see, against the projection itself
dx_add_test(scene/water_shapes_tests)          # rivers, falls and the pattern squares as numbers: water that parts round stones, falls that leave the rock; --cost
dx_add_test(scene/water_waves_tests)            # waves with a height as numbers: as high and long as asked, calm in the shallows, the height over a place, a grid without gaps; --cost
dx_add_test(scene/ripple_field_tests)           # rings on water as numbers: spreading, fading, walls and beaches, a wake, the window that follows; --cost
dx_add_test(scene/terrain_biome_tests)          # biome presets: layers and rules in one step, hand paint kept unless asked, saved with the scene
dx_add_test(scene/terrain_blend_tests)          # biome blending: the mix, the rules mixed, joined biomes blending and agreeing, the brush, saved
dx_add_test(scene/rock_tests)                   # rocks from settings: the ball, the shape, sculpting, the mesh and colours, the component, saved
dx_add_test(scene/rock_asset_tests)             # rock files (.dxrock): the file, as a scattered model, Scatters that place one, a missing one, a linked rock
dx_add_test(scene/skeleton_tests)               # the skeleton evaluator, transforms above a root bone, bounding box of a skinned mesh
dx_add_test(scene/animation_blend_tests)       # poses, blending and crossfades: sampling, short-way rotations, interrupted fades, AnimationSystem::CrossFade
dx_add_test(scene/animation_states_tests)      # animation states: conditions, moments, signals, blends, feet in step, editing, saved, made from a model's clips
dx_add_test(scene/animation_events_tests)      # animation events and root motion: once a pass, which clip is heard, a clip's way, in the game, what events do, saved, footfalls
dx_add_test(scene/keyframes_tests)             # keyframes: the curve, turning, what can be keyed, played in the game, saved, recorded, moved as a whole

dx_add_test(game/game_systems_tests)            # scene cameras (primary, view, frustum), character controller on terrain, rotator, mover, input, game.json
dx_add_test(game/path_following_tests)          # things that go along a path: any frame rate, there and back, round, on a Trigger, on the ground
dx_add_test(game/camera_director_tests)         # which camera the game looks through (priority, blends), ortho lens, spring arms
dx_add_test(game/sample_project_tests)          # samples/Forest: the project Game.exe plays when it is run from the build
dx_add_test(game/game_build_tests)              # File > Build Game: runtime, shaders, the scene and every file it names copied, names rewritten, loaded from there

dx_add_test(serialization/json_tests)           # the JSON model, writer and parser

dx_add_test(assets/asset_names_tests)           # the names scene files use for assets (pure functions)
dx_add_test(assets/engine_root_tests)           # finding the engine's folder (the one that has assets/shaders), from the exe folder or the working directory
dx_add_test(assets/project_tests)               # a project folder (.dxproject: make, open, the file) and the engine's "engine:" names
dx_add_test(assets/engine_asset_bridge_tests)   # naming and finding assets with the model library, no device
dx_add_test(assets/asset_tests)                 # ModelAsset / Instantiate / Animator (meshes are made without a device)
dx_add_test(assets/model_cache_tests)           # an imported model kept ready to load: all of it comes back, nothing stale, a damaged file does no harm
dx_add_test(assets/asset_catalog_tests)         # which model files lie in the assets folder
dx_add_test(assets/asset_index_tests)           # every asset kind, cube map folders, the folder tree, queries, thumbnail maths
dx_add_test(assets/project_import_tests)        # a file copied into the project with what it needs: places, names, nothing twice, all or nothing
dx_add_test(assets/asset_ids_tests)             # a file moved without the editor is still the one a scene means: ids beside the files, copies, merges, what is remembered
dx_add_test(assets/file_moves_tests)            # files and folders renamed, moved and deleted: who names them, what goes along, all or nothing, taken back
dx_add_test(assets/model_import_settings_tests) # the "<model>.import" settings: unit, up axis, texture cap; the size in metres

dx_add_test(renderer/shader_cache_tests)        # shader variant lookup: the integer key, the layout hash, what variants are compiled with, hot reload, zero allocations on a hit
dx_add_test(renderer/render_graph_tests)        # which passes of a picture run, what a wrong order says, a pass gets only what it named, textures that are used again (no GPU)
dx_add_test(renderer/temporal_tests)            # temporal anti-aliasing's arithmetic: the jitter, where the camera saw a point before, what moved (no GPU)
dx_add_test(renderer/render_tests)              # scene extraction: culling, routing, sorting, materials (meshes are made without a device)
dx_add_test(renderer/mesh_lod_tests)            # levels of detail: made at import over the same vertices, submeshes that still meet, the level each object and shadow gets
dx_add_test(renderer/auto_exposure_tests)       # the automatic exposure's arithmetic: what light a picture has, how the eye follows it (no GPU)
dx_add_test(renderer/see_through_tests)               # glass, water and blended things: in which order, and when the picture is copied for them
dx_add_test(renderer/light_tests)               # Scene lights -> the GPU light data
dx_add_test(renderer/cluster_tests)             # clustered light assignment: grid maths, light -> cluster, the shader's pixel -> cluster formula
dx_add_test(renderer/environment_sync_tests)    # scene environment -> sky / lighting: sun, building a sky from a file, tone mapper names, what is copied
dx_add_test(renderer/impostor_tests)            # things far away as pictures of themselves: the views, what can be one, which of a scatter are
dx_add_test(app/window_size_tests GPU)            # a window that changes its size in the middle of a frame: the frame ends as it began, the next one has the new size
dx_add_test(renderer/impostor_render_tests GPU)      # ... in rendered pictures: the picture of a thing against its mesh, from all sides; --look
set_tests_properties(impostor_render_tests PROPERTIES TIMEOUT 300)      # half a minute, most of it compiling shaders; more than one beside a build
dx_add_test(renderer/instance_tests)            # GPU instancing: struct layouts, buffer growth, clipping, the C++ <-> HLSL binding contract
dx_add_test(renderer/shadow_tests)              # cascade fitting, spot / point views, the atlas allocator, which lights get shadows
dx_add_test(renderer/gpu_timings_tests)         # the GPU profiler's bookkeeping (header only)
dx_add_test(renderer/environment_bake_tests)  # image based lighting maths: cube faces, equirect, SH9 diffuse, GGX prefilter, BRDF table, white furnace
dx_add_test(renderer/color_temperature_tests)   # a light's colour temperature and the picture's white balance: 6500 K white, brightness kept
dx_add_test(renderer/tonemap_tests)             # tone mapping curves (C++ copy of the shader's), exposure in stops, the HLSL names the same enumerators

dx_add_test(particles/particle_sim_tests)       # the emitter: fixed step, seeded random numbers, bursts, limits (pure: no scene, no GPU)
dx_add_test(particles/particle_curves_tests)    # size / alpha curves and the colour gradient over a particle's life
dx_add_test(particles/particle_shape_tests)     # where particles are born and launched: point, box, cone, line; wind
dx_add_test(particles/particle_render_tests)    # particles -> GPU instances: sort, culling of the invisible, flipbook, and the C++ <-> HLSL layout / register contract (reads Particle.*.hlsl)
dx_add_test(particles/particle_scene_tests)     # the emitter COMPONENT: ParticleSystem, copying, the scene file form, extraction (camera, frustum)

dx_add_test(rhi/rhi_tests)                      # RHI rules that need no device (buffer description validation)

dx_add_test(resources/material_tests)           # texture slot table, Material's derived texture mask, colour-space aware mips; reads the HLSL (SHADER_DIR)
dx_add_test(resources/material_graph_tests)     # material graphs: nodes and wires, the file, the HLSL made from them (every node is compiled), messages that find their node
dx_add_test(resources/mesh_optimizer_tests)     # the wrapper around meshoptimizer, against the real library
dx_add_test(resources/depth_mesh_tests)        # a mesh's shape alone for the shadow maps: the same triangles, points that are the same are one
dx_add_test(resources/mesh_bvh_tests)          # rays through a mesh's tree of boxes: the same triangle as testing all, sides, dropped on change, built on a worker; the loading bar's registry
dx_add_test(resources/image_decode_tests)       # image files -> 8-bit pixels (stb_image, Radiance HDR, OpenEXR through tinyexr)
dx_add_test(resources/texture_cache_tests)      # cooked textures: decoded once, read back after; names change with the file and the settings; BC7 (CPU)
dx_add_test(rhi/shader_bytecode_cache_tests)   # compiled shaders kept on disk: what names them, a damaged file (the software device)
dx_add_test(assets/model_load_queue_tests)      # reading models beside the program: order, reloads, failures, stopping, and the importer that uses it
dx_add_test(core/module_order_tests)            # which folder of the engine may include which: no two need each other
dx_add_test(core/docs_tests)                    # README.md and docs/ name only files, links and tests that are there
dx_add_test(core/job_system_tests)              # the worker pool: every index once, pools of any size, nested ParallelFor, Submit

dx_add_test(editor/multi_select_tests EDITOR)   # multi-selection: the selection set, delete / duplicate / reparent / move the roots, box select
dx_add_test(editor/placement_tests EDITOR)    # putting things down on things: drop to ground, moving on surfaces, onto a corner
dx_add_test(editor/collider_tools_tests EDITOR) # Colliders in the editor: the drag handles' sums, what the collision view draws, many at once
dx_add_test(editor/measure_tests EDITOR)      # measuring: on the surface of dense and animated models, snapping to what is seen, many measurements at once
dx_add_test(editor/scatter_surfaces_tests EDITOR) # terrains copied, joined, deleted, their layers moved: the Scatters over them follow
dx_add_test(editor/linked_copies_tests EDITOR) # Shift+D: linked copies share mesh, materials, rock; Sync, Unlink, saved and loaded
dx_add_test(editor/viewport_icons_tests EDITOR) # the icons of lights, cameras, emitters (where, which, clicks) and a selected light's shape
dx_add_test(editor/editor_camera_tests EDITOR)  # the editor camera (fly, orbit, pan, zoom, F, axis views), the drags, the game's fly camera
dx_add_test(editor/hierarchy_tests EDITOR)      # scene order (roots, MoveSibling, saved), drops, duplicate, lock / hidden in editor, inspector copy / paste / reset
dx_add_test(editor/undo_history_tests EDITOR)   # undo / redo: scene states, selection by id, limits, refusing what cannot be written back
dx_add_test(editor/unsaved_changes_tests EDITOR)    # the scene has changes that are not saved: after edits, undo, a play session, other names
dx_add_test(editor/undo_pieces_tests EDITOR)    # undo puts back only what is different: whatever was done, handles and materials that stay, sharing, the whole scene as the last resort
dx_add_test(editor/play_mode_tests EDITOR)      # play mode: scene snapshot + restore, the game runtime, PlayMode (Start / Stop, selection, camera)
dx_add_test(editor/play_backup_tests EDITOR)    # what is not saved survives a game that crashes: the copy of a scene, opening it, when it is made, offered and removed
dx_add_test(editor/console_tests EDITOR)        # the engine Log (levels, categories, the file) and the Console's filters, counts and collapsing
dx_add_test(editor/project_startup_tests EDITOR) # which project the editor opens (command line, recent list, default) and carrying its state over
dx_add_test(editor/project_scenes_tests EDITOR) # the project's scene files: listing, folders, names, duplicate
dx_add_test(editor/editor_tests EDITOR)         # selection, hierarchy rows, duplicate / reparent / gizmo write-back, picking, ...
dx_add_test(editor/animation_states_panel_tests EDITOR) # the Animation window with the mouse: boxes, arrows, trying the values; --look writes pictures
dx_add_test(editor/animation_events_view_tests EDITOR) # animation events and root motion in the editor, with the mouse: the strip, footsteps, the sections; --look writes pictures
dx_add_test(editor/scene_assets_tests EDITOR)   # the files a scene uses: the list, the Content Browser on it, "Find file..." and Undo; --look writes pictures
dx_add_test(editor/asset_file_tools_tests EDITOR) # files renamed, moved and deleted in the Content Browser with a scene open: names, Undo, the dialogs, dragging; --look
dx_add_test(editor/material_tools_tests EDITOR) # material files in the editor: made, put on objects, edited in the Inspector, renamed, deleted; --look
dx_add_test(editor/contact_events_inspector_tests EDITOR) # the Inspector's Contact events: one more, taken away, a sound and dust made for them, what is not solid
dx_add_test(editor/physics_layers_window_tests EDITOR)    # the project's physics layers: the window with the ticks, and the lists in the Inspector
dx_add_test(editor/field_rows_tests EDITOR)     # the Inspector's rows of described components: one that only the test knows, and no section leaves out a new setting
dx_add_test(editor/timeline_panel_tests EDITOR) # the Timeline with the mouse: scrub, record, keys moved, copied, deleted; Undo and saving see time 0; --look
dx_add_test(editor/project_programs_tests EDITOR) # which editor and which Game.exe belong to a project with code of its own, and what is said when its code is not in them
dx_add_test(editor/code_build_tests EDITOR)     # Tools > Code: reading compilers, building in the background, stopping, a failed build, the menu, links to files in the Console
dx_add_test(editor/build_game_window_tests EDITOR)   # File > Build Game: the settings kept in the .dxproject, the scenes listed, the build in the background
dx_add_test(editor/collision_costs_tests EDITOR)  # View > Collision costs: what is listed, what is heavy, making it quick again
dx_add_test(editor/material_graph_panel_tests EDITOR) # the Material graph window with the mouse: nodes, wires, undo; the Graph of a material in the Inspector; --look
dx_add_test(editor/content_browser_tests EDITOR) # the Content Browser: favourites, recent files, how it was left, several chosen with the mouse, moved, deleted, added; --look
# the editor's panels through real ImGui frames (ImGui's assertions are the oracle). EditorUiBench.h stubs the renderer, so it is never linked.
dx_add_test(editor/editor_ui_tests EDITOR)      # the hierarchy, the toolbar, the renderer windows, the look
dx_add_test(editor/title_bar_tests EDITOR)      # the title bar the editor draws: its buttons, menus and what moves the window, at every scale; --look writes pictures
dx_add_test(editor/assets_ui_tests EDITOR)      # the Content Browser, importing, asset fields, scene files, prefabs
dx_add_test(editor/viewport_ui_tests EDITOR)    # picking, boxes, the gizmo, icons, measuring, courses and paths, modes, sounds
dx_add_test(editor/inspector_ui_tests EDITOR)   # the Inspector's sections, the tools of the Landscape mode
dx_add_test(editor/scatter_ui_tests EDITOR)     # a Scatter: its section, one thing of it, painting, items from elsewhere

# ---- need a real D3D11 device (run by hand after touching src/RHI, the profiler or the importer) ------------------------
dx_add_test(rhi/d3d11_device_tests GPU)         # queries, fences, V-Sync, the GPU profiler end to end
dx_add_test(rhi/depth_test_mode_tests GPU)    # every depth test draws what its name says: nearer, as far and farther than what is there
dx_add_test(renderer/terrain_paint_render_tests GPU)   # a painted layer shows in the rendered picture
dx_add_test(renderer/terrain_gpu_render_tests GPU)     # the GPU terrain draws the picture the chunk meshes draw (full detail, LOD, shadows, sculpt, holes)
dx_add_test(renderer/lines_tests GPU)                   # lines over the picture (collision shapes): in front, faint behind, whole on a surface
dx_add_test(ui/screen_render_tests GPU)                # text and pictures over the finished picture: exact colours, sharp letters, bars, pictures; --look <folder>
dx_add_test(renderer/render_graph_gpu_tests GPU)       # every setting drawn with every pass where it belongs; textures between passes shared, freed, not piled up
set_tests_properties(render_graph_gpu_tests PROPERTIES TIMEOUT 240)     # (it makes the shaders of every setting)
dx_add_test(renderer/cover_tests GPU)                   # a colour and a picture over the finished picture: a fade, a loading picture
dx_add_test(renderer/selection_outline_tests GPU)       # the outline around a selection: on the edge, fainter behind a wall, nothing elsewhere
dx_add_test(renderer/anti_aliasing_tests GPU)          # the edges against a picture eight times as fine: still, moving camera, moving things; no trembling, no trails
dx_add_test(renderer/ambient_occlusion_tests GPU)      # how much of the sky a floor sees before a wall, against the exact answer; what must not be darkened
dx_add_test(renderer/depth_mesh_render_tests GPU)       # shadows drawn from the meshes' shapes alone are the same, bit for bit; cut-outs too
dx_add_test(renderer/shading_tests GPU)                 # highlights against the formula, reflectance, clear coat, light through leaves, shadows that soften with distance
dx_add_test(renderer/sky_tests GPU)                     # the procedural sky as it is drawn against the cube that lights the scene; stars, drifting clouds
dx_add_test(renderer/exposure_tests GPU)                # automatic exposure: the same picture in any light, over time, at a cut; off is off
dx_add_test(renderer/transparency_tests GPU)            # leaves before leaves, in any order; soft edges and glass still see-through; the debug layer has nothing to say
dx_add_test(renderer/glass_tests GPU)                   # glass and water: what shows through, bent, blurred, coloured; the order; the depth afterwards
dx_add_test(renderer/water_ripples_render_tests GPU)    # rings in the picture where they are in the world; the same picture bit for bit without them; --look, --cost
dx_add_test(renderer/shaders_ahead_render_tests GPU)    # every shader of a scene is there before it is shown; what comes later stands in for a moment
dx_add_test(renderer/view_culling_render_tests GPU)     # with and without culling the same picture, perspective and orthographic
dx_add_test(renderer/light_grid_render_tests GPU)       # lamps near and far light the same with the grid of cells as when every pixel asks every lamp
dx_add_test(renderer/water_bodies_render_tests GPU)     # rivers, falls and lakes in a landscape: --look, --film, --cost
dx_add_test(renderer/particle_picture_tests GPU)       # particles in the picture: soft edges, lit by lamps and shadowed, trails; as before without them; --look
dx_add_test(renderer/device_lost_tests GPU)            # the graphics card is taken away and given back: everything is there again, at any moment; --look
set_tests_properties(device_lost_tests PROPERTIES TIMEOUT 240)          # (it makes every shader of a landscape the first time)
dx_add_test(editor/device_lost_editor_tests EDITOR GPU)    # ... under the editor's interface and the application's loop
dx_add_test(renderer/texture_streaming_tests GPU)      # only the levels of a picture that are seen: the same frame, less memory; its size setting, in place
dx_add_test(renderer/water_waves_render_tests GPU)      # waves on seas, lakes and rivers: they move, run downstream, calm far away and with no strength; --look, --cost
dx_add_test(renderer/material_graph_render_tests GPU)   # node graphs of materials: nothing changed is no pixel changed; glow over time, values without shaders, a dissolve and its shadow
add_test(NAME material_graph_render_tests_glass COMMAND material_graph_render_tests --holes-and-glass)      # its other two parts: each makes many shaders
add_test(NAME material_graph_render_tests_dissolve COMMAND material_graph_render_tests --dissolve)
set_tests_properties(material_graph_render_tests_glass material_graph_render_tests_dissolve PROPERTIES LABELS gpu TIMEOUT 120)
dx_add_test(renderer/reflection_probe_tests GPU)        # Reflection probes: the right wall at the right place, blurred and summed as the exact sums say; no sky in a closed room; when they are taken
dx_add_test(renderer/frame_benchmark GPU)      # not a test: where a big outdoor frame's time goes, CPU and GPU, printed (frame_benchmark [frames] [samples])
dx_add_test(renderer/cliffs_render_tests GPU)      # the rock of steep ground in the picture: all over the wall, uneven, the ground beside it as it was
dx_add_test(renderer/extraction_benchmark)     # not a test: what finding what a picture shows costs the CPU, with 1000 to 50000 objects (extraction_benchmark [objects ...])
dx_add_test(renderer/scene_benchmark GPU)      # not a test: what the frames of a real project's scene cost, standing, turning and walking; writes the pictures
dx_add_test(renderer/edit_benchmark EDITOR GPU)  # not a test: undo, Stop, an undo step, Shift+D on a rock, hover over a big model, timed (edit_benchmark [samples] [rocks] [segments])
dx_add_test(assets/skeleton_import_tests)      # the skeleton of an imported model: the bones of all its meshes, the joints between them
dx_add_test(assets/model_parts_tests)          # lights, a file's own levels of detail, and what a glTF can not be read for or loses: the numbers, no file, no GPU
dx_add_test(assets/model_loader_tests GPU)      # the importer on the REAL sample models (assimp, textures, GPU meshes), then Instantiate + Animator
dx_add_test(assets/model_report GPU)           # not a test: what the engine makes of model files, and a scene with them in it (model_report <project> <model> ... --scene <file>)

# the rules about projects with code of their own (cmake/ProjectCode.cmake, cmake/MakeRoom.cmake): a script, nothing to build
add_test(NAME project_code_tests COMMAND ${CMAKE_COMMAND} "-DROOT=${CMAKE_SOURCE_DIR}" "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/project_code"
                                         -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/project_code_tests.cmake")
set_tests_properties(project_code_tests PROPERTIES LABELS unit TIMEOUT 120)

# 'dx_tests' builds every test:  cmake --build build --target dx_tests
get_property(DXENGINE_ALL_TESTS GLOBAL PROPERTY DXENGINE_ALL_TESTS)
add_custom_target(dx_tests DEPENDS ${DXENGINE_ALL_TESTS})
set_target_properties(dx_tests PROPERTIES FOLDER "Tests")
