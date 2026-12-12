# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     FreeLdr writable RAM disk format host test
# COPYRIGHT:   Copyright 2026 Leeway Open Software
#
# Standalone, like submodules/host-tests/cmlib: compiles the real
# boot/freeldr/freeldr/lib/ramdisk_format.c with a minimal freeldr.h shim.
# Configure with -S submodules/host-tests/freeldr-ramdisk.

cmake_minimum_required(VERSION 3.16)
project(freeldr_ramdisk_host_tests LANGUAGES C)
include(CTest)

get_filename_component(REACTOS_SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(FREELDR_DIR "${REACTOS_SOURCE_ROOT}/boot/freeldr/freeldr")

add_executable(t_ramdisk_zero t_ramdisk_zero.c "${FREELDR_DIR}/lib/ramdisk_format.c")
target_include_directories(t_ramdisk_zero PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/shim"
    "${REACTOS_SOURCE_ROOT}/sdk/include/host"
    "${FREELDR_DIR}/include"
    "${REACTOS_SOURCE_ROOT}/sdk/include")
if(NOT MSVC)
    target_compile_options(t_ramdisk_zero PRIVATE -fshort-wchar -Wall -fsanitize=address,undefined -fno-omit-frame-pointer -g)
    target_link_options(t_ramdisk_zero PRIVATE -fsanitize=address,undefined)
endif()

add_test(NAME freeldr.ramdisk_zero COMMAND t_ramdisk_zero)
