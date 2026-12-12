# PROJECT:     Orosi wiadefui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for wiadefui.dll

add_rc_deps(wiadefui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1000.avi
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1001.avi
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1002.avi
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1003.avi
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1004.avi
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1005.avi
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1006.avi
    ${CMAKE_CURRENT_SOURCE_DIR}/res/103.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/105.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/106.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4001.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4600.bmp)

add_library(wiadefui MODULE
    wiadefui.rc)

set_target_properties(wiadefui PROPERTIES LINKER_LANGUAGE C)
set_module_type(wiadefui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(wiadefui xdk)
add_cd_file(TARGET wiadefui DESTINATION reactos/system32 FOR all)
