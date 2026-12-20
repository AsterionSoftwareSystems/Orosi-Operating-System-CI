# PROJECT:     Orosi wlangpui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for wlangpui.dll

add_rc_deps(wlangpui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/202.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/203.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/216.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/217.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/6051.bmp)

add_library(wlangpui MODULE
    wlangpui.rc)

set_target_properties(wlangpui PROPERTIES LINKER_LANGUAGE C)
set_module_type(wlangpui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(wlangpui xdk)
add_cd_file(TARGET wlangpui DESTINATION reactos/system32 FOR all)
