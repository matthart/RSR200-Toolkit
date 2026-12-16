cmake_minimum_required(VERSION 3.13)
project(rsr200_source)

# The RSR200 code shared with the SoapySDR driver. In the package it lives in
# ../../src; install-into-sdrpp.* copies it to ./common.
if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/common/Receiver.cpp")
    set(RSR200_COMMON "${CMAKE_CURRENT_SOURCE_DIR}/common")
else ()
    set(RSR200_COMMON "${CMAKE_CURRENT_SOURCE_DIR}/../../src")
endif ()

set(SRC
    src/main.cpp
    ${RSR200_COMMON}/Receiver.cpp
    ${RSR200_COMMON}/UsbTransport.cpp
    ${RSR200_COMMON}/FTD3XXLoader.cpp
)

include(${SDRPP_MODULE_CMAKE})

target_include_directories(rsr200_source PRIVATE "${RSR200_COMMON}")
# The file says which program it is for; SDR++ goes by the module's own name
# (rsr200_source), not by the file name.
set_target_properties(rsr200_source PROPERTIES OUTPUT_NAME "rsr200_sdrpp")
