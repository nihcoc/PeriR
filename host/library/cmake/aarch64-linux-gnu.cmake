# SPDX-License-Identifier: LicenseRef-PeriR-NonCommercial-1.0
# Cross-compile libperir (and the perir tool) for the CM4 (64-bit Raspberry Pi OS) on an
# x86_64 Ubuntu host. Ubuntu: apt install g++-aarch64-linux-gnu
#   cmake -S host/library -B build/host-arm64 -DPERIR_WITH_USB=OFF \
#         -DCMAKE_TOOLCHAIN_FILE=host/library/cmake/aarch64-linux-gnu.cmake
# PERIR_WITH_USB=OFF: the CM4 uses PCIe only, and no arm64 libftdi1 is assumed on the host.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER   aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)
set(CMAKE_FIND_ROOT_PATH /usr/aarch64-linux-gnu)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
