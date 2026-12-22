cmake_minimum_required(VERSION 3.13)
project(rsr200_source)

# The RSR200 code shared with the SoapySDR driver. In the package it lives in
# ../../src; install-into-sdrpp.* copies it to ./common.
if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/common/Receiver.cpp")
    set(RSR200_COMMON "${CMAKE_CURRENT_SOURCE_DIR}/common")
    set(RSR200_CMAKE "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
else ()
    set(RSR200_COMMON "${CMAKE_CURRENT_SOURCE_DIR}/../../src")
    set(RSR200_CMAKE "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake")
endif ()

set(SRC
    src/main.cpp
    ${RSR200_COMMON}/Receiver.cpp
    ${RSR200_COMMON}/UsbTransport.cpp
    ${RSR200_COMMON}/LanTransport.cpp
    ${RSR200_COMMON}/FTD3XXLoader.cpp
    ${RSR200_COMMON}/ControlServer.cpp
    ${RSR200_COMMON}/ConfigFile.cpp
)

include(${SDRPP_MODULE_CMAKE})

target_include_directories(rsr200_source PRIVATE "${RSR200_COMMON}")

# The control port for the external panel, with the panel page built in.
include("${RSR200_CMAKE}/RSR200Panel.cmake")
rsr200_embed_panel(rsr200_source)
find_package(Threads REQUIRED)
target_link_libraries(rsr200_source PRIVATE Threads::Threads)
if (WIN32)
    target_link_libraries(rsr200_source PRIVATE ws2_32)
else ()
    target_link_libraries(rsr200_source PRIVATE ${CMAKE_DL_LIBS})
endif ()
# The file says which program it is for; SDR++ goes by the module's own name
# (rsr200_source), not by the file name.
set_target_properties(rsr200_source PROPERTIES OUTPUT_NAME "rsr200_sdrpp")
