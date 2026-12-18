cmake_minimum_required(VERSION 3.10)
project(SoapyRSR200 VERSION 1.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(SoapySDR "0.7" REQUIRED CONFIG)
message(STATUS "Using SoapySDR ${SoapySDR_VERSION} from ${SoapySDR_DIR} (headers ${SoapySDR_INCLUDE_DIRS})")
if(RSR200_EXPECT_SOAPY_DIR)
    file(TO_CMAKE_PATH "${RSR200_EXPECT_SOAPY_DIR}" _expect)
    string(TOLOWER "${_expect}" _expect)
    string(TOLOWER "${SoapySDR_INCLUDE_DIRS}" _found)
    string(FIND "${_found}" "${_expect}" _pos)
    if(_pos EQUAL -1)
        message(FATAL_ERROR "Found SoapySDR headers in ${SoapySDR_INCLUDE_DIRS}, expected under ${_expect}")
    endif()
endif()

SOAPY_SDR_MODULE_UTIL(
    TARGET rsr200Support
    SOURCES
        src/Registration.cpp
        src/SoapyRSR200.cpp
        src/Receiver.cpp
        src/UsbTransport.cpp
        src/LanTransport.cpp
        src/FTD3XXLoader.cpp
        src/ConfigFile.cpp
        src/ControlServer.cpp
)
include(cmake/RSR200Panel.cmake)
rsr200_embed_panel(rsr200Support) # the control panel page, served by the control port
if(WIN32)
    target_link_libraries(rsr200Support PRIVATE ws2_32) # control port
else()
    target_link_libraries(rsr200Support PRIVATE ${CMAKE_DL_LIBS}) # dlopen of libftd3xx.so
endif()
# File name of the module, so that each program's build says what it is for
# (rsr200_onair, rsr200_sdrangel, rsr200_foxsdr). SoapySDR loads every DLL in
# its module folder, whatever its name.
set(RSR200_MODULE_NAME "" CACHE STRING "File name of the SoapySDR module without extension (default: rsr200Support)")
if(RSR200_MODULE_NAME)
    set_target_properties(rsr200Support PROPERTIES OUTPUT_NAME "${RSR200_MODULE_NAME}" PREFIX "")
endif()

option(RSR200_BUILD_TESTS "Build the tests against a simulated RSR200" OFF)
if(RSR200_BUILD_TESTS)
    enable_testing()
    add_executable(test_rsr200 tests/test_rsr200.cpp src/SoapyRSR200.cpp src/Receiver.cpp src/LanTransport.cpp src/FTD3XXLoader.cpp src/ConfigFile.cpp src/ControlServer.cpp)
    target_include_directories(test_rsr200 PRIVATE src)
    rsr200_embed_panel(test_rsr200)
    target_include_directories(test_rsr200 PRIVATE ${SoapySDR_INCLUDE_DIRS})
    target_link_libraries(test_rsr200 ${SoapySDR_LIBRARIES})
    find_package(Threads REQUIRED)
    target_link_libraries(test_rsr200 Threads::Threads ${CMAKE_DL_LIBS})
    if(WIN32)
        target_link_libraries(test_rsr200 ws2_32)
    endif()
    add_test(NAME rsr200 COMMAND test_rsr200)
    # rsr200_server (tools/rsr200_server) against the simulated receiver
    add_executable(test_rsr200_server tests/test_rsr200_server.cpp src/Receiver.cpp src/LanTransport.cpp src/FTD3XXLoader.cpp src/ConfigFile.cpp src/ControlServer.cpp)
    target_include_directories(test_rsr200_server PRIVATE src)
    rsr200_embed_panel(test_rsr200_server)
    target_link_libraries(test_rsr200_server Threads::Threads ${CMAKE_DL_LIBS})
    if(WIN32)
        target_link_libraries(test_rsr200_server ws2_32)
    endif()
    add_test(NAME rsr200_server COMMAND test_rsr200_server)
endif()
