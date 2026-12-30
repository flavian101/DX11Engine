# A game's own code: a project (a folder with a .dxproject) that has C++ in its folder code/ gets an editor and a game of its own, with that
# code in them (game/GameCode.h). The engine is built once and shared.
#
#     cmake -DDXENGINE_ADD_PROJECT=D:/MyGame <build folder>            once: the build folder knows it from then on (DXENGINE_PROJECTS)
#     cmake --build <build folder> --config Release --target MyGameEditor        that and MyGameGame
#
#     <build folder>/Projects/MyGame/<configuration>/Editor.exe, Game.exe
#     <build folder>/Projects/<configuration>.txt                      which projects have which programs, for the editor to read (ProjectPrograms.h):
#                                                                      <project folder>|<name>|<Editor.exe>|<Game.exe>, a line for each
#                                                                      (the first, without a folder, is the engine's own)
#
set(DXENGINE_PROGRAM_LIST "${CMAKE_BINARY_DIR}/Projects/$<CONFIG>.txt")

# The functions up to dx_add_project_code only work with names and folders: tests/cmake/project_code_tests.cmake calls them without a build.

# dx_find_project(<out folder> <out name> <out error> <a project's folder, or its .dxproject>)
#
# The folder as it is on the disk, and a name that a target can have: the .dxproject's.
function(dx_find_project out_folder out_name out_error path)
    set(${out_folder} "" PARENT_SCOPE)
    set(${out_name} "" PARENT_SCOPE)
    set(${out_error} "" PARENT_SCOPE)
    if("${path}" MATCHES ";")
        set(${out_error} "a folder with a ; in its name cannot be built" PARENT_SCOPE)
        return()
    endif()
    file(TO_CMAKE_PATH "${path}" path)
    get_filename_component(path "${path}" ABSOLUTE)
    if(path MATCHES "\\.dxproject$")
        get_filename_component(path "${path}" DIRECTORY)
    endif()
    if(NOT IS_DIRECTORY "${path}")
        set(${out_error} "the folder is not there" PARENT_SCOPE)
        return()
    endif()
    get_filename_component(path "${path}" REALPATH)
    file(GLOB files LIST_DIRECTORIES false "${path}/*.dxproject")       # (sorted: the first by name, as the editor takes it)
    if(NOT files)
        set(${out_error} "it is not a project (no .dxproject file there)" PARENT_SCOPE)
        return()
    endif()
    file(GLOB_RECURSE sources LIST_DIRECTORIES false "${path}/code/*.cpp")
    if(NOT sources)
        set(${out_error} "it has no code (no .cpp file in its folder code/)" PARENT_SCOPE)
        return()
    endif()
    list(GET files 0 file)
    get_filename_component(name "${file}" NAME)
    string(REGEX REPLACE "\\.dxproject$" "" name "${name}")
    string(MAKE_C_IDENTIFIER "${name}" name)
    set(${out_folder} "${path}" PARENT_SCOPE)
    set(${out_name} "${name}" PARENT_SCOPE)
endfunction()

# dx_list_with_project(<out list> <folder> <the list so far ...>)
#
# The list with the folder at its end, once: Windows does not tell D:/Game from d:/game.
function(dx_list_with_project out_list folder)
    set(projects ${ARGN})
    string(TOLOWER "${folder}" wanted)
    foreach(known IN LISTS projects)
        string(TOLOWER "${known}" known)
        if(known STREQUAL wanted)
            set(${out_list} "${projects}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    list(APPEND projects "${folder}")
    set(${out_list} "${projects}" PARENT_SCOPE)
endfunction()

# dx_free_project_name(<out name> <name> <names that are taken ...>)
#
# Two projects may be called the same: the second is Game_2. (Upper and lower case are the same name to a folder.)
function(dx_free_project_name out_name name)
    set(taken "")
    foreach(one IN LISTS ARGN)
        string(TOLOWER "${one}" one)
        list(APPEND taken "${one}")
    endforeach()
    set(free "${name}")
    set(number 2)
    while(TRUE)
        string(TOLOWER "${free}" lower)
        if(NOT lower IN_LIST taken AND NOT TARGET ${free}Editor AND NOT TARGET ${free}Game AND NOT TARGET ${free}Code)
            break()
        endif()
        set(free "${name}_${number}")
        math(EXPR number "${number} + 1")
    endwhile()
    set(${out_name} "${free}" PARENT_SCOPE)
endfunction()

# ---- targets ------------------------------------------------------------------------------------------------------------

# dx_add_project_code(<target> <project folder>)
#
# The C++ in the project's folder code/, compiled once for all the programs that link it. A new file there is found by the next build.
function(dx_add_project_code target folder)
    file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${folder}/code/*.cpp" "${folder}/code/*.h")

    # The editor compares the dates of the code and of the programs. A header that no file includes would not make new programs, and count as not
    # built for ever: so every change compiles this file anew, and that links them again.
    set(stamp "${CMAKE_CURRENT_BINARY_DIR}/${target}.changed.cpp")
    if(NOT EXISTS "${stamp}")
        file(WRITE "${stamp}" "// (touched by the build when anything in the project's folder code/ has changed: cmake/ProjectCode.cmake)\n")
    endif()
    add_custom_command(OUTPUT "${stamp}" COMMAND ${CMAKE_COMMAND} -E touch "${stamp}" DEPENDS ${sources} VERBATIM)

    add_library(${target} OBJECT ${sources} "${stamp}")
    source_group(TREE "${folder}/code" PREFIX "code" FILES ${sources})
    target_include_directories(${target} PUBLIC "${folder}/code")
    target_link_libraries(${target} PUBLIC DXEngineCore)
    dx_dynamic_debugging(${target})
endfunction()

# dx_add_project(<name> <project folder>)
#
# <name>Editor and <name>Game, into a folder of their own: they are called Editor.exe and Game.exe there, and find each other and the engine's files.
function(dx_add_project name folder)
    dx_add_project_code(${name}Code "${folder}")
    dx_add_game_program(${name}Game ${name}Code)
    dx_add_editor_program(${name}Editor ${name}Game ${name}Code)

    set_target_properties(${name}Game   PROPERTIES OUTPUT_NAME Game)
    set_target_properties(${name}Editor PROPERTIES OUTPUT_NAME Editor
        VS_DEBUGGER_COMMAND_ARGUMENTS "--project \"${folder}\"")         # F5 opens the project that the code is for
    set_target_properties(${name}Code ${name}Game ${name}Editor PROPERTIES
        FOLDER "Projects/${name}"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Projects/${name}/$<CONFIG>"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Projects/${name}/$<CONFIG>")      # (Editor.lib: the exe exports two names, see Main.h)

    # The editor builds its own code while it runs, and Windows does not let a program that runs be overwritten
    foreach(program IN ITEMS ${name}Game ${name}Editor)
        add_custom_command(TARGET ${program} PRE_LINK
            COMMAND ${CMAKE_COMMAND} "-DEXE=$<TARGET_FILE:${program}>" -P "${CMAKE_SOURCE_DIR}/cmake/MakeRoom.cmake"
            VERBATIM)
    endforeach()
endfunction()

# dx_add_projects()
#
# All the projects this build folder knows, and the new one of DXENGINE_ADD_PROJECT. One that cannot be built is left out with a warning, so a
# project that was moved does not stand in the way of the engine.
function(dx_add_projects)
    set(DXENGINE_PROJECTS "" CACHE STRING "The projects whose own code is built (folders); DXENGINE_ADD_PROJECT adds one")
    if(DXENGINE_ADD_PROJECT)
        set(new "${DXENGINE_ADD_PROJECT}")
        unset(DXENGINE_ADD_PROJECT CACHE)                                # it is said once
        dx_find_project(folder name error "${new}")
        if(error)
            message(FATAL_ERROR "The project '${new}' cannot be added: ${error}.")
        endif()
        dx_list_with_project(all "${folder}" ${DXENGINE_PROJECTS})
        set_property(CACHE DXENGINE_PROJECTS PROPERTY VALUE "${all}")
    endif()

    set(names "")
    set(lines "|Editor|$<TARGET_FILE:Editor>|$<TARGET_FILE:Game>\n")
    foreach(project IN LISTS DXENGINE_PROJECTS)
        dx_find_project(folder name error "${project}")
        if(error)
            message(WARNING "The project '${project}' is left out: ${error}. (To forget it, take it out of DXENGINE_PROJECTS.)")
            continue()
        endif()
        dx_free_project_name(name ${name} ${names})
        list(APPEND names ${name})
        dx_add_project(${name} "${folder}")
        message(STATUS "Project ${name}: ${folder}")
        string(APPEND lines "${folder}|${name}|$<TARGET_FILE:${name}Editor>|$<TARGET_FILE:${name}Game>\n")
    endforeach()
    file(GENERATE OUTPUT "${DXENGINE_PROGRAM_LIST}" CONTENT "${lines}")
endfunction()
