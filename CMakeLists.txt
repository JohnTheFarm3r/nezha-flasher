cmake_minimum_required(VERSION 3.24)
project(LOSXiaomi17UltraFlasher LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(IMGUI third_party/imgui)
add_executable(flasher WIN32
    src/main.cpp src/app.cpp src/ui_kit.cpp src/dialogs.cpp src/flows.cpp src/job.cpp src/device.cpp src/diag.cpp
    src/github.cpp src/http.cpp src/archive.cpp src/sha256.cpp src/proc.cpp src/settings.cpp
    src/platform_tools.cpp src/util.cpp src/app.rc
    ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp
    ${IMGUI}/backends/imgui_impl_win32.cpp ${IMGUI}/backends/imgui_impl_dx11.cpp
    third_party/miniz/miniz.c)

set_target_properties(flasher PROPERTIES OUTPUT_NAME "LOS-Xiaomi17Ultra-Flasher")
target_include_directories(flasher PRIVATE src ${IMGUI} ${IMGUI}/backends third_party third_party/miniz)
target_compile_definitions(flasher PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS
    MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
target_compile_options(flasher PRIVATE /utf-8 /W3 /MP)
target_link_options(flasher PRIVATE /MANIFEST:NO)
target_link_libraries(flasher PRIVATE d3d11 dxgi d3dcompiler dwmapi winhttp bcrypt crypt32 wintrust advapi32 shell32 ole32 comdlg32 shcore)
