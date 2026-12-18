# rsr200_control: the RSR200 control panel in a window of its own (no browser).
# Uses the system's web view through the webview library (MIT,
# github.com/webview/webview), fetched at configure time:
#   Windows: WebView2 (in Windows 10 and 11; the SDK headers come from NuGet)
#   Linux:   GTK 3 + WebKitGTK 4.1 (apt install libgtk-3-dev libwebkit2gtk-4.1-dev)
#
#   cmake -S tools/rsr200_control -B build-panel
#   cmake --build build-panel --config Release
cmake_minimum_required(VERSION 3.16)
project(rsr200_control LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

set(WEBVIEW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_INSTALL_TARGETS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_ENABLE_CHECKS OFF CACHE BOOL "" FORCE)
set(WEBVIEW_ENABLE_PACKAGING OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
set(WEBVIEW_BUILD_STATIC_LIBRARY OFF CACHE BOOL "" FORCE)
# MinGW has no EventToken.h, which the WebView2 headers need: webview brings one
if(MINGW)
    set(WEBVIEW_USE_COMPAT_MINGW ON CACHE BOOL "" FORCE)
endif()
# GTK 3: it can keep a window on top (GTK 4 cannot)
set(WEBVIEW_WEBKITGTK_API "4.1" CACHE STRING "")

include(FetchContent)
FetchContent_Declare(webview
    GIT_REPOSITORY https://github.com/webview/webview.git
    GIT_TAG 3ab4b5d722438fc8a13e6ca830c5e2372d19a01d # 0.12.0
    GIT_SHALLOW FALSE)
FetchContent_MakeAvailable(webview)

if(WIN32)
    add_executable(rsr200_control WIN32 main.cpp rsr200_control.rc) # rc: the antenna icon
else()
    add_executable(rsr200_control main.cpp)
endif()
target_link_libraries(rsr200_control PRIVATE webview::core)
if(WIN32)
    set_target_properties(rsr200_control PROPERTIES OUTPUT_NAME "RSR200_control") # RSR200_control.exe
endif()
if(WIN32)
    target_link_libraries(rsr200_control PRIVATE ws2_32 shell32)
    if(MSVC)
        set_property(TARGET rsr200_control PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
    if(MINGW)
        target_link_options(rsr200_control PRIVATE -static)
    endif()
else()
    install(TARGETS rsr200_control RUNTIME DESTINATION bin)
endif()
