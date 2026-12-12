# PROJECT:     Orosi cxcredprov.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for cxcredprov.dll

add_rc_deps(cxcredprov.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1000.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/1100.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/1100.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/1100.svg)

add_library(cxcredprov MODULE
    cxcredprov.rc)

set_target_properties(cxcredprov PROPERTIES LINKER_LANGUAGE C)
set_module_type(cxcredprov win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(cxcredprov xdk)
add_cd_file(TARGET cxcredprov DESTINATION reactos/system32 FOR all)
