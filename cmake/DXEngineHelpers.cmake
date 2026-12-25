# Helpers shared by the engine, the editor and the applications.

# dx_stage_directory(<target> <source_dir> <dest_dir>)
#
# Copies <source_dir> next to the built executable of <target>, into <exe folder>/<dest_dir>.
#
# The engine finds its shaders and assets under the "project root": the nearest folder above the executable (or the working
# directory) that has assets/shaders (ProjectRoot, app/Main.h). Staging puts what the application needs in that folder.
#
# CMake >= 3.26 can copy only what changed, so the copy is its own target that runs on every build (a shader edit is picked
# up without relinking the application, and an unchanged tree costs a directory scan). Older CMake can only copy everything,
# so there it stays a POST_BUILD step (it then runs only when the application is relinked).
function(dx_stage_directory target source_dir dest_dir)
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.26)
        string(MAKE_C_IDENTIFIER "${target}_stage_${dest_dir}" stage_target)
        add_custom_target(${stage_target} ALL
            COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
                "${source_dir}" "$<TARGET_FILE_DIR:${target}>/${dest_dir}"
            COMMENT "Staging ${dest_dir} for ${target}")
        add_dependencies(${target} ${stage_target})
        set_target_properties(${stage_target} PROPERTIES FOLDER "Staging")
    else()
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${source_dir}" "$<TARGET_FILE_DIR:${target}>/${dest_dir}")
    endif()
endfunction()

# dx_enable_pch(<target>)
#
# Precompiles dxpch.h for <target> (option DXENGINE_USE_PCH). Visual Studio's own projects did this; plain CMake did not.
# A file that does not start with  #include "dxpch.h"  is left out: those files are meant to build without the Windows
# headers (pure logic the tests link), and a forced include would quietly make them depend on <Windows.h>.
function(dx_enable_pch target)
    if(NOT DXENGINE_USE_PCH)
        return()
    endif()
    target_precompile_headers(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${DXENGINE_PCH_HEADER}>")
    get_target_property(target_sources ${target} SOURCES)
    foreach(source IN LISTS target_sources)
        if(source MATCHES "\\.cpp$")
            file(STRINGS "${source}" first_include LIMIT_COUNT 1 REGEX "^[ \t]*#[ \t]*include")
            if(NOT first_include MATCHES "dxpch\\.h")
                set_source_files_properties("${source}" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
            endif()
        endif()
    endforeach()
endfunction()

# dx_embed_windows_resources(<target>)
#
# Compiles engine.rc (the window icon, see Window.cpp) into an APPLICATION. It cannot live in the engine library: a linker
# drops resources of a static library that nothing refers to.
function(dx_embed_windows_resources target)
    if(MSVC)
        target_sources(${target} PRIVATE "${DXENGINE_RESOURCE_SCRIPT}")
        source_group("Resources" FILES "${DXENGINE_RESOURCE_SCRIPT}")
    endif()
endfunction()

# dx_utf8_names(<target>)
#
# File names are UTF-8 everywhere in the engine. Without this Windows reads a narrow string in the system's old code page: a file called in
# another script than the system's could not be opened, and looking through a folder with one in it failed. Every program and test has it.
function(dx_utf8_names target)
    if(MSVC)
        target_sources(${target} PRIVATE "${CMAKE_SOURCE_DIR}/cmake/Utf8.manifest")
        source_group("Resources" FILES "${CMAKE_SOURCE_DIR}/cmake/Utf8.manifest")
    endif()
endfunction()

# dx_windows_application(<target>)
#
# A window program, not a console one: no command prompt opens next to it. What the engine says goes to the editor's Console, the
# debugger and .cache/logs/<program>.log (core/Log.h) instead. The entry point stays main() (app/Main.h): mainCRTStartup.
function(dx_windows_application target)
    set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE TRUE)
    if(MSVC)
        target_link_options(${target} PRIVATE "/ENTRY:mainCRTStartup")
    endif()
endfunction()
