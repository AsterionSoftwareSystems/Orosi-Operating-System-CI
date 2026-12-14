cmake_minimum_required(VERSION 3.16)
project(exfatlib_host LANGUAGES C CXX)
include(CTest)

# Host build of the exFAT formatter/checker: the portable core over FatFs with
# a file-backed sector device, plus the image tests the CI runs under
# ASan/UBSan and cross-checks with exfatprogs' fsck.exfat where available.

option(EXFATLIB_SANITIZE "Build the library and the tests under AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

set(EXFATLIB_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
set(EXFATLIB_FATFS_DIR "${EXFATLIB_ROOT}/../../3rdparty/fatfs")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(exfatlib_host STATIC
    "${EXFATLIB_FATFS_DIR}/ff.c"
    "${EXFATLIB_FATFS_DIR}/ffunicode.c"
    "${EXFATLIB_ROOT}/src/core.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/hostenv.cpp")
target_include_directories(exfatlib_host PUBLIC "${EXFATLIB_ROOT}/include" "${EXFATLIB_FATFS_DIR}" "${CMAKE_CURRENT_LIST_DIR}")
# __REACTOS__ selects the patent-free exFAT branches of the in-tree FatFs
# (README.reactos); on a Windows host the SDK-types path keeps ff.h away from
# the windows.h umbrella and its own TCHAR.
target_compile_definitions(exfatlib_host PUBLIC FF_LFN_UNICODE=1 __REACTOS__)
if(WIN32)
    target_compile_definitions(exfatlib_host PUBLIC FF_USE_REACTOS_TYPES UNICODE _UNICODE)
endif()
target_compile_options(exfatlib_host PRIVATE -Wall -Wextra)

add_executable(exfat_image exfat_image.cpp)
target_link_libraries(exfat_image exfatlib_host)

if(EXFATLIB_SANITIZE)
    foreach(t exfatlib_host exfat_image)
        target_compile_options(${t} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -g)
        target_link_options(${t} PRIVATE -fsanitize=address,undefined)
    endforeach()
endif()

if(BUILD_TESTING)
    find_program(FSCK_EXFAT fsck.exfat)
    set(IMG "${CMAKE_CURRENT_BINARY_DIR}/images")
    file(MAKE_DIRECTORY "${IMG}")

    # name / MiB / sector / label ("-" none, %XXXX a UTF-16 unit) / cluster KiB (0 = default) / expected cluster bytes / full
    function(exfat_image_case name mib sector label cluster expect_cluster full)
        set(args format "${IMG}/${name}.img" ${mib} ${sector} "${label}" ${cluster})
        if(full)
            list(APPEND args --full)
        endif()
        add_test(NAME format_${name} COMMAND exfat_image ${args})
        set_tests_properties(format_${name} PROPERTIES FIXTURES_SETUP img_${name})
        add_test(NAME check_${name} COMMAND exfat_image check "${IMG}/${name}.img" ${sector} "${label}" ${expect_cluster})
        set_tests_properties(check_${name} PROPERTIES FIXTURES_REQUIRED img_${name})
        if(FSCK_EXFAT)
            add_test(NAME fsck_${name} COMMAND ${FSCK_EXFAT} -n "${IMG}/${name}.img")
            set_tests_properties(fsck_${name} PROPERTIES FIXTURES_REQUIRED img_${name})
        endif()
    endfunction()

    exfat_image_case(64m_512 64 512 "TESTVOL" 0 4096 OFF)
    exfat_image_case(300m_4k 300 4096 "%00C9XFAT-%00DC" 0 32768 OFF)
    exfat_image_case(2g_512 2048 512 "-" 0 32768 OFF)
    exfat_image_case(64m_512_c64k 64 512 "C64K" 64 65536 OFF)
    exfat_image_case(16m_512_full 16 512 "FULL" 0 4096 ON)
    exfat_image_case(40g_4k 40960 4096 "BIGVOL" 0 131072 OFF)

    add_test(NAME reject_long_label COMMAND exfat_image format "${IMG}/badlabel.img" 32 512 "TWELVECHARSX" 0)
    set_tests_properties(reject_long_label PROPERTIES WILL_FAIL TRUE)
    add_test(NAME reject_bad_cluster COMMAND exfat_image format "${IMG}/badcluster.img" 32 512 "-" 3)
    set_tests_properties(reject_bad_cluster PROPERTIES WILL_FAIL TRUE)
    add_test(NAME reject_not_exfat COMMAND exfat_image check "${IMG}/zeros.img" 512 "-" 0)
    set_tests_properties(reject_not_exfat PROPERTIES WILL_FAIL TRUE FIXTURES_REQUIRED img_zeros)
    add_test(NAME make_zeros COMMAND exfat_image zeros "${IMG}/zeros.img" 8)
    set_tests_properties(make_zeros PROPERTIES FIXTURES_SETUP img_zeros)
endif()
