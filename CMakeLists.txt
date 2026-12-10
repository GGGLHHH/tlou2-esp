cmake_minimum_required(VERSION 3.20)
# 版本号只写在这一处；发版时标签要和它一致（v<版本号>），CI 会核对
project(tlou2_esp VERSION 1.2.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(IMGUI_DIR ${CMAKE_SOURCE_DIR}/third_party/imgui)
set(APP_SOURCES src/main.cpp src/overlay.cpp src/process.cpp src/game.cpp src/hook_link.cpp src/textdb.cpp)
# 注入用的 DLL 编完复制到固定位置，主程序当资源带着（单文件成品，运行时再写到 %LOCALAPPDATA%）
set(HOOK_EMBED_DLL ${CMAKE_BINARY_DIR}/embed/tlou2_hook.dll)
configure_file(src/hook_res.rc.in ${CMAKE_BINARY_DIR}/hook_res.rc @ONLY)
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp ${IMGUI_DIR}/imgui_tables.cpp ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_win32.cpp ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp)

add_executable(tlou2_esp WIN32 ${APP_SOURCES} ${IMGUI_SOURCES} ${CMAKE_BINARY_DIR}/hook_res.rc)
target_include_directories(tlou2_esp PRIVATE ${IMGUI_DIR} ${IMGUI_DIR}/backends)
target_compile_definitions(tlou2_esp PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN IMGUI_DISABLE_DEMO_WINDOWS)
target_compile_options(tlou2_esp PRIVATE /utf-8 /MP)
set_source_files_properties(${APP_SOURCES} PROPERTIES COMPILE_OPTIONS "/W4")
set_source_files_properties(src/main.cpp PROPERTIES COMPILE_DEFINITIONS "TLOU2_ESP_VERSION=\"${PROJECT_VERSION}\"")
target_link_libraries(tlou2_esp PRIVATE d3d11 dxgi dwmapi bcrypt)

# 注入用的 DLL：魔法子弹 / 静默瞄准在游戏线程上改子弹方向。主程序带着它，需要时自己装进游戏；tlou2_inject 是开发用的装 / 卸工具
add_library(tlou2_hook SHARED src/hook/hook_dll.cpp)
target_compile_definitions(tlou2_hook PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(tlou2_hook PRIVATE /utf-8 /W4 /EHa)
add_custom_command(TARGET tlou2_hook POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:tlou2_hook> ${HOOK_EMBED_DLL})
add_dependencies(tlou2_esp tlou2_hook)
add_executable(tlou2_inject src/hook/inject.cpp)
target_compile_definitions(tlou2_inject PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(tlou2_inject PRIVATE /utf-8 /W4)