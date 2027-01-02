# Debug, Development, Release: the three ways to build.
#
#   Debug        nothing optimised, every check there is (checked iterators and heap, the D3D11 debug layer). About ten times the
#                processor time of Release: in a big scene the graphics card waits for it.
#   Development  optimised like Release, with asserts and debug information. The one to work in.
#   Release      optimised, no asserts, no debug information. What a game ships, and what is measured.
#
# Development can still be debugged: with a compiler that has it (Visual Studio 2022 17.14 or newer) it is built for C++ Dynamic
# Debugging. The optimised program runs; beside it lies an unoptimised copy (Editor.alt.exe), and Visual Studio's debugger goes on in that
# one for just the functions a breakpoint or a step is in. dx_dynamic_debugging() below says which targets have the copy.

get_property(DXENGINE_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(DXENGINE_MULTI_CONFIG)
    set(CMAKE_CONFIGURATION_TYPES Debug Development Release)      # (CMake's other two, MinSizeRel and RelWithDebInfo, are not used)
endif()

# Off where nobody debugs what was built (tools/build_and_test.ps1, which GitHub runs): Development then has its asserts and no debug information. Every
# test is a program of its own, and its debug information is most of what it takes on the disk.
option(DXENGINE_DEBUG_INFO "Development has debug information (and C++ Dynamic Debugging)" ON)
set(DXENGINE_DEVELOPMENT_ZI "")
set(DXENGINE_DEVELOPMENT_LINK "")
if(DXENGINE_DEBUG_INFO)
    set(DXENGINE_DEVELOPMENT_ZI " /Zi")
    set(DXENGINE_DEVELOPMENT_LINK "/debug ")
endif()

# CMake knows no flags for a configuration of our own. The asserts are on (no NDEBUG) for what we compile; ThirdParty.cmake turns them
# off for the libraries.
foreach(language C CXX)
    if(MSVC)
        set(CMAKE_${language}_FLAGS_DEVELOPMENT "/O2 /Ob2${DXENGINE_DEVELOPMENT_ZI}")
    else()
        set(CMAKE_${language}_FLAGS_DEVELOPMENT "-O2 -g")
    endif()
endforeach()
set(CMAKE_RC_FLAGS_DEVELOPMENT "")
set(CMAKE_STATIC_LINKER_FLAGS_DEVELOPMENT "")
foreach(kind EXE SHARED MODULE)
    if(MSVC)
        # (functions that are the same stay apart, NOICF: a breakpoint in one must not stop in another)
        set(CMAKE_${kind}_LINKER_FLAGS_DEVELOPMENT "${DXENGINE_DEVELOPMENT_LINK}/INCREMENTAL:NO /OPT:REF /OPT:NOICF")
    else()
        set(CMAKE_${kind}_LINKER_FLAGS_DEVELOPMENT "")
    endif()
endforeach()

# A 64-bit cl.exe 19.44 (Visual Studio 2022 17.14) or newer. clang-cl says MSVC too, but does not have it.
set(DXENGINE_DYNAMIC_DEBUGGING OFF)
if(DXENGINE_DEBUG_INFO AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 19.44 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(DXENGINE_DYNAMIC_DEBUGGING ON)
endif()

# dx_dynamic_debugging(<target>)
#
# <target> gets the unoptimised copy in Development. For our libraries and applications. Not for the third-party libraries (they are
# stepped over) nor for the tests, a hundred programs that would each be there twice: debug those in Debug. A library must be made with
# the option as well as compiled with it, or a program that has the copy cannot be linked.
function(dx_dynamic_debugging target)
    if(NOT DXENGINE_DYNAMIC_DEBUGGING)
        return()
    endif()
    # /bigobj: the second copy doubles the sections of a file, and the big ones (BuiltinComponents.cpp) go over the 65279 an .obj may have.
    target_compile_options(${target} PRIVATE "$<$<AND:$<CONFIG:Development>,$<COMPILE_LANGUAGE:CXX>>:/dynamicdeopt>")
    target_compile_options(${target} PRIVATE "$<$<AND:$<CONFIG:Development>,$<COMPILE_LANGUAGE:CXX>>:/bigobj>")
    get_target_property(type ${target} TYPE)
    if(type STREQUAL "STATIC_LIBRARY")
        set_property(TARGET ${target} APPEND PROPERTY STATIC_LIBRARY_OPTIONS "$<$<CONFIG:Development>:/dynamicdeopt>")
    else()
        target_link_options(${target} PRIVATE "$<$<CONFIG:Development>:/dynamicdeopt>")
    endif()
endfunction()
