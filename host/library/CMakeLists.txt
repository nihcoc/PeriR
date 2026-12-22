# SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
# libperir: PeriR host library (docs/host-api.md). Linux: libperir.so with the PCIe and libftdi1
# USB backends. Windows: perir.dll with the D2XX USB backend (ftd2xx.dll loaded at run time),
# native MSVC/MinGW or cross-compiled with cmake/mingw-w64-x86_64.cmake.
cmake_minimum_required(VERSION 3.16)
project(perir VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

option(PERIR_RF_VERBOSE "print ADI driver messages to stdout" OFF)
option(PERIR_WERROR "treat warnings in PeriR sources as errors" ON)
option(PERIR_WITH_USB "build the FT2232HL USB transport (OFF for the CM4, which uses PCIe only)" ON)

get_filename_component(PERIR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(NOOS "${PERIR_ROOT}/third_party/adi-no-os")
set(TRANSPORT "${PERIR_ROOT}/host/transport")

# ---------------------------------------------------------------- ADI no-OS (unmodified)
add_library(perir_noos OBJECT
  ${NOOS}/drivers/rf-transceiver/ad9361/ad9361.c
  ${NOOS}/drivers/rf-transceiver/ad9361/ad9361_api.c
  ${NOOS}/drivers/rf-transceiver/ad9361/ad9361_conv.c
  ${NOOS}/drivers/rf-transceiver/ad9361/ad9361_util.c
  ${NOOS}/drivers/axi_core/axi_adc_core/axi_adc_core.c
  ${NOOS}/drivers/axi_core/axi_dac_core/axi_dac_core.c
  ${NOOS}/drivers/api/no_os_spi.c
  ${NOOS}/drivers/api/no_os_gpio.c
  ${NOOS}/util/no_os_util.c)
# util/no_os_alloc.c and no_os_mutex.c are replaced by rf/perir_noos_platform.c (their weak
# definitions do not link in a MinGW DLL)
set(NOOS_INCLUDES
  ${CMAKE_CURRENT_SOURCE_DIR}/rf
  ${NOOS}/drivers/rf-transceiver/ad9361
  ${NOOS}/drivers/axi_core/axi_adc_core
  ${NOOS}/drivers/axi_core/axi_dac_core
  ${NOOS}/include)
target_include_directories(perir_noos PRIVATE ${NOOS_INCLUDES})
# the ADI sources are compiled as published; their warnings are not PeriR's to fix
target_compile_options(perir_noos PRIVATE -w)
if(PERIR_RF_VERBOSE)
  target_compile_definitions(perir_noos PRIVATE PERIR_RF_VERBOSE)
endif()

# ---------------------------------------------------------------- PeriR sources
set(PERIR_C_SOURCES
  rf/perir_rf.c
  rf/perir_noos_platform.c
  rf/perir_ad9364_init.c)
set(PERIR_CXX_SOURCES
  src/backend.cpp
  src/errors.cpp
  src/device.cpp
  src/rf.cpp
  src/stream.cpp
  src/convert.cpp)

if(PERIR_WITH_USB)
  list(APPEND PERIR_CXX_SOURCES ${TRANSPORT}/usb_ftdi/usb_proto.cpp ${TRANSPORT}/usb_ftdi/usb_backend.cpp)
  if(WIN32)
    list(APPEND PERIR_CXX_SOURCES ${TRANSPORT}/usb_ftdi/windows/ftdi_io_d2xx.cpp)
  else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBFTDI REQUIRED IMPORTED_TARGET libftdi1 libusb-1.0)
    list(APPEND PERIR_CXX_SOURCES ${TRANSPORT}/usb_ftdi/linux/ftdi_io_libftdi.cpp)
  endif()
else()
  list(APPEND PERIR_CXX_SOURCES ${TRANSPORT}/usb_ftdi/usb_none.cpp)
endif()
if(WIN32)
  list(APPEND PERIR_CXX_SOURCES ${TRANSPORT}/pcie_linux/pcie_none.cpp)
else()
  list(APPEND PERIR_CXX_SOURCES ${TRANSPORT}/pcie_linux/pcie_backend.cpp)
  list(APPEND PERIR_C_SOURCES ${TRANSPORT}/pcie_linux/pcie_uapi.c)
endif()

add_library(perir SHARED ${PERIR_C_SOURCES} ${PERIR_CXX_SOURCES} $<TARGET_OBJECTS:perir_noos>)
target_include_directories(perir
  PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
          ${TRANSPORT}/usb_ftdi
          ${TRANSPORT}/pcie_linux
          ${PERIR_ROOT}/host/driver/include
          ${NOOS_INCLUDES})
target_include_directories(perir_noos PRIVATE ${PERIR_ROOT}/host/driver/include)
target_compile_definitions(perir PRIVATE PERIR_BUILDING_LIBRARY)
if(PERIR_RF_VERBOSE)
  target_compile_definitions(perir PRIVATE PERIR_RF_VERBOSE)
endif()
set(PERIR_WARN -Wall -Wextra)
if(PERIR_WERROR)
  list(APPEND PERIR_WARN -Werror)
endif()
target_compile_options(perir PRIVATE ${PERIR_WARN})
set_target_properties(perir PROPERTIES VERSION ${PROJECT_VERSION} SOVERSION 0)

find_package(Threads REQUIRED)
target_link_libraries(perir PRIVATE Threads::Threads)
if(WIN32)
  # static C/C++ runtime: perir.dll then needs no MinGW DLLs next to it
  target_link_options(perir PRIVATE -static -static-libgcc -static-libstdc++)
  set_target_properties(perir PROPERTIES PREFIX "")
else()
  if(PERIR_WITH_USB)
    target_link_libraries(perir PRIVATE PkgConfig::LIBFTDI)
  endif()
  target_link_options(perir PRIVATE -Wl,--no-undefined)
endif()

install(TARGETS perir LIBRARY DESTINATION lib RUNTIME DESTINATION bin ARCHIVE DESTINATION lib)
install(FILES include/perir.h DESTINATION include)
