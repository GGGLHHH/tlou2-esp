cmake_minimum_required(VERSION 3.20)
# 版本号只写在这一处；发版时标签要和它一致（v<版本号>），CI 会核对
project(tlou2_esp VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(IMGUI_DIR ${CMAKE_SOURCE_DIR}/third_party/imgui)
set(APP_SOURCES src/main.cpp src/overlay.cpp src/process.cpp src/game.cpp)
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp ${IMGUI_DIR}/imgui_tables.cpp ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_win32.cpp ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp)

add_executable(tlou2_esp WIN32 ${APP_SOURCES} ${IMGUI_SOURCES})
target_include_directories(tlou2_esp PRIVATE ${IMGUI_DIR} ${IMGUI_DIR}/backends)
target_compile_definitions(tlou2_esp PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN IMGUI_DISABLE_DEMO_WINDOWS)
target_compile_options(tlou2_esp PRIVATE /utf-8 /MP)
set_source_files_properties(${APP_SOURCES} PROPERTIES COMPILE_OPTIONS "/W4")
set_source_files_properties(src/main.cpp PROPERTIES COMPILE_DEFINITIONS "TLOU2_ESP_VERSION=\"${PROJECT_VERSION}\"")
target_link_libraries(tlou2_esp PRIVATE d3d11 dxgi dwmapi)