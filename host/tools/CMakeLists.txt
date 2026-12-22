# SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
# perir command-line tool. Linux, or Windows with the same toolchain file as libperir:
#   cmake -S host/tools -B build/tools && cmake --build build/tools
cmake_minimum_required(VERSION 3.16)
project(perir_tools VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(PERIR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
if(NOT TARGET perir)
  add_subdirectory(${PERIR_ROOT}/host/library ${CMAKE_BINARY_DIR}/libperir)
endif()

add_executable(perir-cli perir_cli.cpp)
set_target_properties(perir-cli PROPERTIES OUTPUT_NAME perir)
target_link_libraries(perir-cli PRIVATE perir)
target_compile_options(perir-cli PRIVATE -Wall -Wextra -Werror)
if(WIN32)
  target_link_options(perir-cli PRIVATE -static -static-libgcc -static-libstdc++)
endif()
install(TARGETS perir-cli RUNTIME DESTINATION bin)
