# PROJECT:     Orosi wsecedit.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for wsecedit.dll

add_rc_deps(wsecedit.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/205.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/211.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/220.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/221.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/223.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/224.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/242.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/243.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/248.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/249.bmp)

add_library(wsecedit MODULE
    wsecedit.rc)

set_target_properties(wsecedit PROPERTIES LINKER_LANGUAGE C)
set_module_type(wsecedit win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(wsecedit xdk)
add_cd_file(TARGET wsecedit DESTINATION reactos/system32 FOR all)
