# PROJECT:     Orosi sdiageng.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for sdiageng.dll

add_rc_deps(sdiageng.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/CHECK.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/CHECK.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/CHECK.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/COLLAPSE.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/COLLAPSE.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/COLLAPSE.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/ERROR.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/ERROR.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/ERROR.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/EXPAND.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/EXPAND.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/EXPAND.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/INFO.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/INFO.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/INFO.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/PRINT.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/PRINT.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/PRINT.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/WARNING.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/WARNING.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/WARNING.PNG)

add_library(sdiageng MODULE
    sdiageng.rc)

set_target_properties(sdiageng PROPERTIES LINKER_LANGUAGE C)
set_module_type(sdiageng win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(sdiageng xdk)
add_cd_file(TARGET sdiageng DESTINATION reactos/system32 FOR all)
