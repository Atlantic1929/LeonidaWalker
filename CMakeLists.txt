cmake_minimum_required(VERSION 3.20)
project(LeonidaWalker CXX)

include(CTest)
if(BUILD_TESTING)
    add_executable(native_collision_tests tests/native_collision_tests.cpp)
    target_include_directories(native_collision_tests PRIVATE src)
    target_compile_features(native_collision_tests PRIVATE cxx_std_17)
    add_test(NAME native_collision_tests COMMAND native_collision_tests)
    add_executable(editor_project_tests tests/editor_project_tests.cpp src/model_asset.cpp)
    target_include_directories(editor_project_tests PRIVATE src)
    target_compile_features(editor_project_tests PRIVATE cxx_std_17)
    add_test(NAME editor_project_tests COMMAND editor_project_tests)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # tek başına çalışan .exe

set(IMGUI ${CMAKE_SOURCE_DIR}/third_party/imgui)

# ray traced shadows: the compute shader (shader model 6.5, inline ray queries) is compiled by dxc from the
# Windows SDK into a header; dxil.dll next to dxc signs it
find_program(DXC_EXE dxc HINTS "$ENV{WindowsSdkVerBinPath}/x64" "$ENV{WindowsSdkBinPath}/$ENV{WindowsSDKVersion}/x64" REQUIRED)
add_custom_command(
    OUTPUT ${CMAKE_BINARY_DIR}/rt_shadow_cs.h
    COMMAND ${DXC_EXE} -nologo -T cs_6_5 -E main -O3 -Vn g_rtShadowCS -Fh ${CMAKE_BINARY_DIR}/rt_shadow_cs.h ${CMAKE_SOURCE_DIR}/src/rt_shadow.hlsl
    DEPENDS ${CMAKE_SOURCE_DIR}/src/rt_shadow.hlsl
    COMMENT "dxc rt_shadow.hlsl")
add_executable(LeonidaWalker WIN32
    src/collision_gpu.cpp src/editor_world.cpp src/model_asset.cpp src/project_textures.cpp
    src/editor_selection.cpp
    src/main.cpp
    src/ttpf.cpp
    src/mesh_view.cpp
    src/rpf9_ui.cpp src/atlas.cpp src/world_view.cpp src/sky.cpp src/clouds.cpp src/ao.cpp src/bloom.cpp src/rain.cpp src/lamps.cpp src/rt_shadow.cpp src/d3d12_layer.cpp src/rpf9.cpp src/places.cpp src/native_mesh.cpp src/special.cpp src/world_index.cpp src/timecycle_files.cpp src/pso.cpp src/readers.cpp src/texdict.cpp src/service.cpp src/effects.cpp src/rig.cpp src/clothes.cpp src/clothes_data.cpp src/hair.cpp
    ${CMAKE_BINARY_DIR}/rt_shadow_cs.h
    src/app.rc
    ${IMGUI}/imgui.cpp
    ${IMGUI}/imgui_draw.cpp
    ${IMGUI}/imgui_tables.cpp
    ${IMGUI}/imgui_widgets.cpp
    ${IMGUI}/backends/imgui_impl_win32.cpp
    ${IMGUI}/backends/imgui_impl_dx11.cpp
)
target_include_directories(LeonidaWalker PRIVATE src ${IMGUI} ${IMGUI}/backends ${CMAKE_BINARY_DIR})
target_compile_definitions(LeonidaWalker PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
target_compile_options(LeonidaWalker PRIVATE /utf-8 /W3)
target_link_libraries(LeonidaWalker PRIVATE d3d11 d3d12 dxgi pdh d3dcompiler windowscodecs ole32 shell32 comdlg32)
target_link_options(LeonidaWalker PRIVATE /MANIFEST:NO /MAP)

# Encrypted tables and files (crypt.h). Its own small library: its headers need C++20. Without the folder the bridge does this part.
add_library(leonida_crypt STATIC src/crypt.cpp)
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

# İsteğe bağlı BCPack + BC6H çözücüsü: bcpack-rs (MIT OR Apache-2.0), build.bat tarafından derlenir
if(BCPACK_LIB AND EXISTS "${BCPACK_LIB}")
    target_compile_definitions(LeonidaWalker PRIVATE TTPF_HAVE_BCPACK)
    target_link_libraries(LeonidaWalker PRIVATE "${BCPACK_LIB}" ws2_32 userenv bcrypt ntdll advapi32 synchronization)
    message(STATUS "BCPack: ${BCPACK_LIB}")
else()
    message(STATUS "BCPack: yok (cargo bulunamadı)")
endif()

# testing aid: a copy of Microsoft's Direct3D 12 with its checks (d3d12_layer.cpp)
if(DEFINED ENV{DX12_DEBUG_COPY})
    target_compile_definitions(LeonidaWalker PRIVATE DX12_DEBUG_COPY=$ENV{DX12_DEBUG_COPY})
endif()
