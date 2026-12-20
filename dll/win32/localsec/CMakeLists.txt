# PROJECT:     Orosi localsec.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for localsec.dll

add_rc_deps(localsec.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/5099.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/5102.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/5103.bmp)

add_library(localsec MODULE
    localsec.rc)

set_target_properties(localsec PROPERTIES LINKER_LANGUAGE C)
set_module_type(localsec win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(localsec xdk)
add_cd_file(TARGET localsec DESTINATION reactos/system32 FOR all)
