# PROJECT:     Orosi dot3gpui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for dot3gpui.dll

add_rc_deps(dot3gpui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/202.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/203.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/216.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/217.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/231.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/232.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/233.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/234.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/235.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/236.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/237.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/238.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/6004.bmp)

add_library(dot3gpui MODULE
    dot3gpui.rc)

set_target_properties(dot3gpui PROPERTIES LINKER_LANGUAGE C)
set_module_type(dot3gpui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(dot3gpui xdk)
add_cd_file(TARGET dot3gpui DESTINATION reactos/system32 FOR all)
