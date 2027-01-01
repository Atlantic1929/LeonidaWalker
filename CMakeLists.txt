cmake_minimum_required(VERSION 3.20)
project(LeonidaWalker CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # an .exe that needs nothing beside it

add_compile_options($<$<CXX_COMPILER_ID:MSVC>:/MP>)      # several files at a time
set(IMGUI ${CMAKE_SOURCE_DIR}/third_party/imgui)

# ray traced shadows: the compute shader (shader model 6.5, inline ray queries) is compiled by dxc from the
# Windows SDK into a header; dxil.dll next to dxc signs it
find_program(DXC_EXE dxc HINTS "$ENV{WindowsSdkVerBinPath}/x64" "$ENV{WindowsSdkBinPath}/$ENV{WindowsSDKVersion}/x64" REQUIRED)
add_custom_command(
    OUTPUT ${CMAKE_BINARY_DIR}/rt_shadow_cs.h
    COMMAND ${DXC_EXE} -nologo -T cs_6_5 -E main -O3 -Vn g_rtShadowCS -Fh ${CMAKE_BINARY_DIR}/rt_shadow_cs.h ${CMAKE_SOURCE_DIR}/src/shaders/rt/rt_shadow.hlsl
    DEPENDS ${CMAKE_SOURCE_DIR}/src/shaders/rt/rt_shadow.hlsl
    COMMENT "dxc rt_shadow.hlsl")
# the other shaders are compiled when the program first runs: their text is put into it
file(GLOB_RECURSE SHADERS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/shaders/*.hlsl)
add_executable(embed_shaders tools/embed_shaders.cpp)
add_custom_command(
    OUTPUT ${CMAKE_BINARY_DIR}/shaders.stamp
    BYPRODUCTS ${CMAKE_BINARY_DIR}/shaders.cpp ${CMAKE_BINARY_DIR}/shaders.h
    COMMAND embed_shaders ${CMAKE_SOURCE_DIR}/src/shaders ${CMAKE_BINARY_DIR}
    COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_BINARY_DIR}/shaders.stamp
    DEPENDS embed_shaders ${SHADERS}
    COMMENT "src/shaders")
add_custom_target(shader_text DEPENDS ${CMAKE_BINARY_DIR}/shaders.stamp)

# the program's own files, by module (docs/CODE_MAP.md); crypt.cpp is a small library of its own, below
set(MODULES core formats world materials render characters vehicles ui)
set(FILES)
set(FOLDERS)
foreach(m ${MODULES})
    file(GLOB found CONFIGURE_DEPENDS src/${m}/*.cpp src/${m}/*.h)
    list(APPEND FILES ${found})
    list(APPEND FOLDERS src/${m})
endforeach()
list(FILTER FILES EXCLUDE REGEX "/crypt\\.cpp$")
source_group(TREE ${CMAKE_SOURCE_DIR}/src FILES ${FILES})
add_executable(LeonidaWalker WIN32
    ${CMAKE_BINARY_DIR}/shaders.cpp
    ${FILES}
    ${CMAKE_BINARY_DIR}/rt_shadow_cs.h
    src/app.rc
    ${IMGUI}/imgui.cpp
    ${IMGUI}/imgui_draw.cpp
    ${IMGUI}/imgui_tables.cpp
    ${IMGUI}/imgui_widgets.cpp
    ${IMGUI}/backends/imgui_impl_win32.cpp
    ${IMGUI}/backends/imgui_impl_dx11.cpp
)
add_dependencies(LeonidaWalker shader_text)
target_include_directories(LeonidaWalker PRIVATE ${FOLDERS} ${IMGUI} ${IMGUI}/backends ${CMAKE_BINARY_DIR})
target_compile_definitions(LeonidaWalker PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
target_compile_options(LeonidaWalker PRIVATE /utf-8 /W3)
target_link_libraries(LeonidaWalker PRIVATE d3d11 d3d12 dxgi pdh d3dcompiler windowscodecs ole32 shell32 comdlg32)
target_link_options(LeonidaWalker PRIVATE /MANIFEST:NO /MAP:${CMAKE_BINARY_DIR}/LeonidaWalker.map)
set_target_properties(LeonidaWalker PROPERTIES RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_BINARY_DIR})

# Encrypted tables and files (crypt.h). Its own small library: its headers need C++20. Without the folder the bridge does this part.
add_library(leonida_crypt STATIC src/formats/crypt.cpp)
target_compile_options(leonida_crypt PRIVATE /utf-8 /W3)
if(EXISTS ${CMAKE_SOURCE_DIR}/third_party/rpf9crypt/CMakeLists.txt)
    add_subdirectory(third_party/rpf9crypt)
    target_compile_definitions(leonida_crypt PRIVATE LW_CRYPT)
    target_link_libraries(leonida_crypt PRIVATE rpf9crypt)
    target_link_libraries(LeonidaWalker PRIVATE delayimp)
    target_link_options(LeonidaWalker PRIVATE /DELAYLOAD:unicorn.dll)     # the program starts without it too
    rpf9crypt_copy_runtime(LeonidaWalker)
endif()
target_link_libraries(LeonidaWalker PRIVATE leonida_crypt)

# optional BCPack + BC6H decoder: bcpack-rs (MIT OR Apache-2.0), built by build.bat
if(BCPACK_LIB AND EXISTS "${BCPACK_LIB}")
    target_compile_definitions(LeonidaWalker PRIVATE TTPF_HAVE_BCPACK)
    target_link_libraries(LeonidaWalker PRIVATE "${BCPACK_LIB}" ws2_32 userenv bcrypt ntdll advapi32 synchronization)
    message(STATUS "BCPack: ${BCPACK_LIB}")
else()
    message(STATUS "BCPack: none (no cargo)")
endif()

# testing aid: a copy of Microsoft's Direct3D 12 with its checks (d3d12_layer.cpp)
if(DEFINED ENV{DX12_DEBUG_COPY})
    target_compile_definitions(LeonidaWalker PRIVATE DX12_DEBUG_COPY=$ENV{DX12_DEBUG_COPY})
endif()
