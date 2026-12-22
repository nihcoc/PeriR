# SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
# SoapyPeriR: SoapySDR module "perir" on libperir. Built against SoapySDR 0.8 (Q11); the
# module is installed where SoapySDR's own CMake helper puts modules for this SoapySDR
# (lib/SoapySDR/modules0.8 under the install prefix; `SoapySDRUtil --info` lists the
# search paths), never into a hard-coded directory.
#   cmake -S soapy/SoapyPeriR -B build/soapy && cmake --build build/soapy
cmake_minimum_required(VERSION 3.16)
project(SoapyPeriR VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(SoapySDR "0.8" CONFIG REQUIRED)

# libperir from this repository (an installed libperir works the same with find_library)
get_filename_component(PERIR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
if(NOT TARGET perir)
  add_subdirectory(${PERIR_ROOT}/host/library ${CMAKE_BINARY_DIR}/libperir)
endif()

SOAPY_SDR_MODULE_UTIL(
  TARGET perirSupport
  SOURCES SoapyPeriR.cpp
  LIBRARIES perir)
target_compile_options(perirSupport PRIVATE -Wall -Wextra -Werror)
