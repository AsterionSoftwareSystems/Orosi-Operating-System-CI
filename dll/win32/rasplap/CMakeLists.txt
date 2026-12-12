# PROJECT:     Orosi rasplap.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for rasplap.dll

add_rc_deps(rasplap.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/7000.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/7001.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/7002.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/7003.bmp)

add_library(rasplap MODULE
    rasplap.rc)

set_target_properties(rasplap PROPERTIES LINKER_LANGUAGE C)
set_module_type(rasplap win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(rasplap xdk)
add_cd_file(TARGET rasplap DESTINATION reactos/system32 FOR all)
