# rsr200_server: the RSR200 as an rtl_tcp server (for welle.io and other rtl_tcp
# clients) with a control port for the panel. Needs no SoapySDR, only a C++14
# compiler. Windows (MSVC or MinGW) and Linux.
#
#   cmake -S tools/rsr200_server -B build-tcp
#   cmake --build build-tcp --config Release
cmake_minimum_required(VERSION 3.15)
project(rsr200_server LANGUAGES CXX)
if(WIN32)
    enable_language(RC)
endif()

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(RSR200_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../../src")
add_executable(rsr200_server
    main.cpp
    ${RSR200_SRC}/Receiver.cpp
    ${RSR200_SRC}/UsbTransport.cpp
    ${RSR200_SRC}/LanTransport.cpp
    ${RSR200_SRC}/FTD3XXLoader.cpp
    ${RSR200_SRC}/ConfigFile.cpp
    ${RSR200_SRC}/ControlServer.cpp
)
target_include_directories(rsr200_server PRIVATE "${RSR200_SRC}")
include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/RSR200Panel.cmake")
rsr200_embed_panel(rsr200_server) # the control panel page, served by the control port
find_package(Threads REQUIRED)
target_link_libraries(rsr200_server Threads::Threads)
if(WIN32)
    target_sources(rsr200_server PRIVATE rsr200_server.rc) # the antenna icon
    target_link_libraries(rsr200_server ws2_32)
else()
    target_link_libraries(rsr200_server ${CMAKE_DL_LIBS}) # dlopen of libftd3xx.so
    install(TARGETS rsr200_server RUNTIME DESTINATION bin)
endif()
if(MSVC)
    # One exe without the Visual C++ runtime DLLs.
    set_property(TARGET rsr200_server PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
if(MINGW)
    target_link_options(rsr200_server PRIVATE -static)
endif()
