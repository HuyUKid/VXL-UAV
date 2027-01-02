cmake_minimum_required(VERSION 3.16)

set(TEST8_CASE "1" CACHE STRING "Week 8 test to run (1, 2, 3 or 4)")
if(NOT TEST8_CASE MATCHES "^[1-4]$")
    message(FATAL_ERROR "TEST8_CASE must be 1, 2, 3 or 4")
endif()

set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/firmware/secure_proto")
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(test8)
