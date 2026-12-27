# Third-party libraries. Everything lives in DXEngine/vendor (git submodules, except stb and miniaudio) and is built here, once, as
# plain static libraries that the engine links by target name.

set(DXENGINE_VENDOR_DIR "${CMAKE_SOURCE_DIR}/DXEngine/vendor")

# In Development the libraries with a CMakeLists.txt of their own are built as in Release: their asserts are for their authors. (ImGui and
# ImGuizmo, defined here, keep theirs: they tell of mistakes in OUR panels.)
foreach(language C CXX)
    set(DXENGINE_SAVED_${language}_FLAGS_DEVELOPMENT "${CMAKE_${language}_FLAGS_DEVELOPMENT}")
    string(APPEND CMAKE_${language}_FLAGS_DEVELOPMENT " -DNDEBUG")
endforeach()

# ---- assimp: model import ---------------------------------------------------------------------------------------------
# Only the library: its unit tests, command line tools and install rules would be built (and its warnings treated as
# errors) on every build of this project for nothing.
set(ASSIMP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ASSIMP_TOOLS OFF CACHE BOOL "" FORCE)
set(ASSIMP_INSTALL OFF CACHE BOOL "" FORCE)
set(ASSIMP_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
add_subdirectory(${DXENGINE_VENDOR_DIR}/assimp)

# ---- meshoptimizer (zeux/meshoptimizer, MIT): vertex cache + vertex fetch optimisation and levels of detail of imported meshes
set(MESHOPT_BUILD_DEMO OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_GLTFPACK OFF CACHE BOOL "" FORCE)
set(MESHOPT_INSTALL OFF CACHE BOOL "" FORCE)
# Optimised in Debug builds too: unoptimised, its simplifier makes a model's levels of detail several times slower on every import.
# Its interface is plain C (pointers and numbers), so nothing else has to match. Only this subdirectory sees the changed flags.
set(DXENGINE_SAVED_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
if(MSVC)
    string(REPLACE "/RTC1" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
    string(REPLACE "/Od" "/O2" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
    string(REPLACE "/Ob0" "/Ob2" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
endif()
add_subdirectory(${DXENGINE_VENDOR_DIR}/meshoptimizer)

# ---- Jolt Physics (jrouwe/JoltPhysics, MIT, v5.7.0): collision and physics, used only inside src/physics ------------------
# Optimised in Debug builds too, like meshoptimizer above (its asserts stay on there). Its other defaults that do not fit ours:
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)      # we use the DLL runtime
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)         # (quick linking)
set(CPP_RTTI_ENABLED ON CACHE BOOL "" FORCE)                      # we derive from its classes
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)    # it would stop the program on harmless maths elsewhere
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(ENABLE_OBJECT_STREAM OFF CACHE BOOL "" FORCE)                 # its own file format, debug drawing and profiler: not used
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
foreach(jolt_compute JPH_USE_DX12 JPH_USE_VK JPH_USE_CPU_COMPUTE)  # only its hair simulation computes with these
    set(${jolt_compute} OFF CACHE BOOL "" FORCE)
endforeach()
foreach(jolt_set USE_AVX USE_AVX2 USE_LZCNT USE_TZCNT USE_F16C USE_FMADD)   # so that a game starts on older processors as well
    set(${jolt_set} OFF CACHE BOOL "" FORCE)
endforeach()
add_subdirectory(${DXENGINE_VENDOR_DIR}/JoltPhysics/Build ${CMAKE_BINARY_DIR}/DXEngine/vendor/JoltPhysics)
set(CMAKE_CXX_FLAGS_DEBUG "${DXENGINE_SAVED_CXX_FLAGS_DEBUG}")

# ---- miniaudio (mackron/miniaudio, public domain or MIT-0, v0.11.26) with stb_vorbis: sound files, mixing, loudspeakers; used only inside src/audio -----
add_subdirectory(${DXENGINE_VENDOR_DIR}/miniaudio)

# ---- DirectXTex (microsoft/DirectXTex, MIT): DDS files and BC compression for the cooked texture cache -----------------
# Only the library. BUILD_DX11 keeps its GPU BC6H / BC7 encoder (its shaders are compiled with the SDK's fxc); the CPU
# encoders are run from the engine's own job system, so OpenMP is not used.
set(BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(BUILD_SAMPLE OFF CACHE BOOL "" FORCE)
set(BUILD_DX11 ON CACHE BOOL "" FORCE)
set(BUILD_DX12 OFF CACHE BOOL "" FORCE)
set(BC_USE_OPENMP OFF CACHE BOOL "" FORCE)
add_subdirectory(${DXENGINE_VENDOR_DIR}/DirectXTex)

foreach(language C CXX)
    set(CMAKE_${language}_FLAGS_DEVELOPMENT "${DXENGINE_SAVED_${language}_FLAGS_DEVELOPMENT}")
endforeach()

# ---- Dear ImGui, DOCKING branch ----------------------------------------------------------------------------------------
# (the submodule follows the 'docking' branch of the fork, see .gitmodules)
#
# The fork has no CMakeLists.txt (it ships ImGui.vcxproj for Visual Studio), so the library is defined here.
# The platform + renderer backends are part of the library.
set(IMGUI_DIR ${DXENGINE_VENDOR_DIR}/imgui)

if(EXISTS ${IMGUI_DIR}/CMakeLists.txt)
    add_subdirectory(${IMGUI_DIR})
else()
    add_library(ImGui STATIC
        ${IMGUI_DIR}/imgui.cpp
        ${IMGUI_DIR}/imgui_draw.cpp
        ${IMGUI_DIR}/imgui_tables.cpp
        ${IMGUI_DIR}/imgui_widgets.cpp
        ${IMGUI_DIR}/imgui_demo.cpp)
    target_include_directories(ImGui PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends)
    if(WIN32)
        target_sources(ImGui PRIVATE
            ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
            ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp)
        target_link_libraries(ImGui PUBLIC d3d11 d3dcompiler dxgi dwmapi)
    endif()
endif()

# ---- ImGuizmo: the transform gizmo of the editor, built on top of the ImGui target above ------------------------------
set(IMGUIZMO_DIR ${DXENGINE_VENDOR_DIR}/ImGuizmo)
add_library(ImGuizmo STATIC ${IMGUIZMO_DIR}/src/ImGuizmo.cpp)
target_include_directories(ImGuizmo PUBLIC ${IMGUIZMO_DIR}/src)
target_link_libraries(ImGuizmo PUBLIC ImGui)

# ---- header-only libraries: EnTT (the scene's registry), stb_image, tinyexr ---------------------------------------------
add_library(dx_vendor_headers INTERFACE)
target_include_directories(dx_vendor_headers INTERFACE
    ${DXENGINE_VENDOR_DIR}/stb
    ${DXENGINE_VENDOR_DIR}/tinyexr
    ${DXENGINE_VENDOR_DIR}/entt/src
)

# Keep the third-party targets together in the Visual Studio solution
foreach(vendor_target assimp zlibstatic meshoptimizer Jolt miniaudio DirectXTex ImGui ImGuizmo)
    if(TARGET ${vendor_target})
        set_target_properties(${vendor_target} PROPERTIES FOLDER "ThirdParty")
    endif()
endforeach()

# ---- the texts of their licenses, for what is part of a program that is handed on: staged beside the Editor and the Game (licenses/), and
# Build Game takes the folder along
set(DXENGINE_LICENSE_DIR "${CMAKE_BINARY_DIR}/licenses")
foreach(license "JoltPhysics/LICENSE=JoltPhysics" "assimp/LICENSE=assimp" "DirectXTex/LICENSE=DirectXTex" "entt/LICENSE=EnTT"
                "meshoptimizer/LICENSE.md=meshoptimizer" "miniaudio/LICENSE=miniaudio" "tinyexr/LICENSE=tinyexr")
    string(REPLACE "=" ";" license "${license}")
    list(GET license 0 license_file)
    list(GET license 1 license_name)
    configure_file("${DXENGINE_VENDOR_DIR}/${license_file}" "${DXENGINE_LICENSE_DIR}/${license_name}.txt" COPYONLY)
endforeach()
