# SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
# Builds perir_minimal against libperir. By default libperir is built from host/library in the
# same tree (add_subdirectory); -DPERIR_PREBUILT=<dir with libperir.so> links an existing build
# (for example build/host) instead.
#
#     cmake -S examples/cpp -B build/examples-cpp && cmake --build build/examples-cpp
cmake_minimum_required(VERSION 3.16)
project(perir_minimal LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(PERIR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(PERIR_PREBUILT "" CACHE PATH "directory holding a built libperir.so (empty: build host/library)")

add_executable(perir_minimal perir_minimal.cpp)
target_compile_options(perir_minimal PRIVATE -Wall -Wextra -Werror)

if(PERIR_PREBUILT)
  find_library(PERIR_LIB NAMES perir PATHS "${PERIR_PREBUILT}" NO_DEFAULT_PATH REQUIRED)
  target_include_directories(perir_minimal PRIVATE "${PERIR_ROOT}/host/library/include")
  target_link_libraries(perir_minimal PRIVATE "${PERIR_LIB}")
else()
  add_subdirectory("${PERIR_ROOT}/host/library" libperir)
  target_link_libraries(perir_minimal PRIVATE perir)
endif()
