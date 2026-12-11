# Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
# SPDX-License-Identifier: GPL-3.0-or-later

spec2def(wpdshext.dll wpdshext.spec)

list(APPEND SOURCE
    folder.c
    guids.c
    items.c
    main.c
    ui.c
    wpdshext.h)

add_rc_deps(wpdshext.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/681.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/683.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/701.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/702.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/703.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/704.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/705.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/706.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/707.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/710.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/711.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/712.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/713.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/714.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/715.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/740.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/750.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/751.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/752.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/753.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/754.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/755.ico)

add_library(wpdshext MODULE
    ${SOURCE}
    wpdshext.rc
    ${CMAKE_CURRENT_BINARY_DIR}/wpdshext.def)

set_module_type(wpdshext win32dll UNICODE)
target_compile_definitions(wpdshext PRIVATE __WINESRC__)
target_link_libraries(wpdshext uuid wine)
add_importlibs(wpdshext shell32 shlwapi ole32 oleaut32 user32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET wpdshext DESTINATION reactos/system32 FOR all)
