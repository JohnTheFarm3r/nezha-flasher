cmake_minimum_required(VERSION 3.22)
project(flasher LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The pages and the flashing steps are shared with the Windows version.
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../../..)
set(IMGUI ${ROOT}/third_party/imgui)

add_library(flasher SHARED
    main_android.cpp platform_android.cpp proc_android.cpp usb_bridge.cpp usb_io.cpp java.cpp
    ${ROOT}/src/app.cpp ${ROOT}/src/ui_kit.cpp ${ROOT}/src/flows.cpp ${ROOT}/src/job.cpp ${ROOT}/src/device.cpp
    ${ROOT}/src/github.cpp ${ROOT}/src/archive.cpp ${ROOT}/src/settings.cpp ${ROOT}/src/util.cpp
    ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp
    ${IMGUI}/backends/imgui_impl_opengl3.cpp
    ${ROOT}/third_party/miniz/miniz.c)
target_include_directories(flasher PRIVATE . compat ${ROOT}/src ${IMGUI} ${IMGUI}/backends ${ROOT}/third_party ${ROOT}/third_party/miniz)
target_compile_definitions(flasher PRIVATE MINIZ_NO_ZLIB_COMPATIBLE_NAMES IMGUI_IMPL_OPENGL_ES3)
target_compile_options(flasher PRIVATE -O2 -Wall -Wno-unused-function -Wno-unused-variable -Wno-unused-const-variable -fvisibility=hidden)
target_link_libraries(flasher PRIVATE GLESv3 EGL android log)
target_link_options(flasher PRIVATE -Wl,-z,max-page-size=16384 -Wl,--gc-sections)
