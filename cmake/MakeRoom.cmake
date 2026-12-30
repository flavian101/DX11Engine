# cmake -DEXE=<a program that is about to be linked> -P MakeRoom.cmake
#
# Windows does not let a program that runs be overwritten, but it may be renamed: it goes on under the other name, and the new one takes its
# place. One that does not run is left alone (the linker of a Debug build goes on from it). What earlier builds renamed goes as soon as it has ended.
if(ASK)                                                              # (called by itself, below) fails when the program runs
    file(LOCK "${EXE}" GUARD PROCESS TIMEOUT 0)                      # opens it for writing, which Windows refuses then, and writes nothing
    return()
endif()

file(GLOB old LIST_DIRECTORIES false "${EXE}.old*")
foreach(one IN LISTS old)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E rm -f "${one}" OUTPUT_QUIET ERROR_QUIET)      # (one that still runs stays)
endforeach()
if(NOT EXISTS "${EXE}")
    return()
endif()

execute_process(COMMAND "${CMAKE_COMMAND}" "-DEXE=${EXE}" -DASK=ON -P "${CMAKE_CURRENT_LIST_FILE}" RESULT_VARIABLE running OUTPUT_QUIET ERROR_QUIET)
if(NOT running EQUAL 0)
    foreach(number RANGE 1 100)
        if(NOT EXISTS "${EXE}.old${number}")
            file(RENAME "${EXE}" "${EXE}.old${number}" RESULT failed)
            if(NOT failed EQUAL 0)
                message(STATUS "${EXE} is in use and cannot be renamed: ${failed}")
            endif()
            return()
        endif()
    endforeach()
endif()
