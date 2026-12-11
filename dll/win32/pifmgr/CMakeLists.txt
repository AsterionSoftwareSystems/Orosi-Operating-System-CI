# PROJECT:     LiberNT pifmgr.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for pifmgr.dll

add_rc_deps(pifmgr.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/11.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/12.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/13.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/14.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/15.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/16.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/17.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/18.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/19.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/20.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/21.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/22.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/23.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/24.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/25.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/26.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/27.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/28.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/29.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/30.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/31.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/32.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/33.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/34.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/35.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/36.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/37.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/38.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/39.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/5.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/6.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/7.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/8.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/9.ico)

add_library(pifmgr MODULE
    pifmgr.rc)

set_target_properties(pifmgr PROPERTIES LINKER_LANGUAGE C)
set_module_type(pifmgr win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(pifmgr xdk)
add_cd_file(TARGET pifmgr DESTINATION reactos/system32 FOR all)
