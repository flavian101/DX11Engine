# Third-party libraries. Everything lives in DXEngine/vendor (git submodules, except stb) and is built here, once, as
# plain static libraries that the engine links by target name.

set(DXENGINE_VENDOR_DIR "${CMAKE_SOURCE_DIR}/DXEngine/vendor")

# ---- assimp: model import ---------------------------------------------------------------------------------------------
# Only the library: its unit tests, command line tools and install rules would be built (and its warnings treated as
# errors) on every build of this project for nothing.
set(ASSIMP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ASSIMP_TOOLS OFF CACHE BOOL "" FORCE)
set(ASSIMP_INSTALL OFF CACHE BOOL "" FORCE)
set(ASSIMP_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
add_subdirectory(${DXENGINE_VENDOR_DIR}/assimp)

# ---- meshoptimizer (zeux/meshoptimizer, MIT): vertex cache + vertex fetch optimisation of imported meshes -------------
set(MESHOPT_BUILD_DEMO OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_GLTFPACK OFF CACHE BOOL "" FORCE)
set(MESHOPT_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(${DXENGINE_VENDOR_DIR}/meshoptimizer)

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
foreach(vendor_target assimp zlibstatic meshoptimizer ImGui ImGuizmo)
    if(TARGET ${vendor_target})
        set_target_properties(${vendor_target} PROPERTIES FOLDER "ThirdParty")
    endif()
endforeach()
