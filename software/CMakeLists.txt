# SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
# perir-ui: the PeriR handheld UI (Qt 5 Widgets, C++17). Reaches the hardware only through
# libperir (host/library, AGENTS.md rule 12). Build:
#   cmake -S software -B build/software && cmake --build build/software
cmake_minimum_required(VERSION 3.16)
project(perir_ui VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(PERIR_UI_WERROR "treat warnings in the UI sources as errors" ON)

find_package(Qt5 5.12 REQUIRED COMPONENTS Widgets)
find_package(Threads REQUIRED)

# libperir from the same tree, unless a parent project already defines it
if(NOT TARGET perir)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../host/library ${CMAKE_CURRENT_BINARY_DIR}/libperir)
endif()

set(PERIR_UI_WARN -Wall -Wextra)
if(PERIR_UI_WERROR)
  list(APPEND PERIR_UI_WARN -Werror)
endif()

add_library(perir_dsp STATIC dsp/fft.cpp dsp/spectrum.cpp)
target_include_directories(perir_dsp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(perir_dsp PRIVATE ${PERIR_UI_WARN})

add_library(perir_core STATIC core/radio.cpp core/radio.hpp core/ring.hpp)
target_link_libraries(perir_core PUBLIC perir perir_dsp Qt5::Core Threads::Threads)
target_compile_options(perir_core PRIVATE ${PERIR_UI_WARN})
set_target_properties(perir_core PROPERTIES AUTOMOC ON)

add_executable(perir-ui
  ui/main.cpp
  ui/mainwindow.cpp ui/mainwindow.hpp
  ui/freqentry.cpp ui/freqentry.hpp
  ui/waterfall.cpp ui/waterfall.hpp)
target_link_libraries(perir-ui PRIVATE perir_core Qt5::Widgets)
target_compile_options(perir-ui PRIVATE ${PERIR_UI_WARN})
set_target_properties(perir-ui PROPERTIES AUTOMOC ON)

install(TARGETS perir-ui RUNTIME DESTINATION bin)
