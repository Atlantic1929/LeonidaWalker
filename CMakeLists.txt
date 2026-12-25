cmake_minimum_required(VERSION 3.20)
project(LeonidaWalker CXX)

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
    src/main.cpp
    src/ttpf.cpp
    src/bridge.cpp
    src/mesh_view.cpp
    src/rpf9_ui.cpp src/atlas.cpp src/world_view.cpp src/sky.cpp src/lamps.cpp src/rt_shadow.cpp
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

# İsteğe bağlı BCPack + BC6H çözücüsü: bcpack-rs (MIT OR Apache-2.0), build.bat tarafından derlenir
if(BCPACK_LIB AND EXISTS "${BCPACK_LIB}")
    target_compile_definitions(LeonidaWalker PRIVATE TTPF_HAVE_BCPACK)
    target_link_libraries(LeonidaWalker PRIVATE "${BCPACK_LIB}" ws2_32 userenv bcrypt ntdll advapi32 synchronization)
    message(STATUS "BCPack: ${BCPACK_LIB}")
else()
    message(STATUS "BCPack: yok (cargo bulunamadı)")
endif()
