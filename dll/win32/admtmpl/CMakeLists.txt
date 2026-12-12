# PROJECT:     Orosi admtmpl.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for admtmpl.dll (resource-only module; the Windows snap-in code is not part of Orosi)

add_rc_deps(admtmpl.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3300.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3301.bmp)

add_library(admtmpl MODULE
    admtmpl.rc)

set_target_properties(admtmpl PROPERTIES LINKER_LANGUAGE C)
set_module_type(admtmpl win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(admtmpl xdk)
add_cd_file(TARGET admtmpl DESTINATION reactos/system32 FOR all)
