# Helpers shared by the application targets (Editor, Game).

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
