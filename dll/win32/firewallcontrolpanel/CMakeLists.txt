# PROJECT:     Orosi firewallcontrolpanel.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for firewallcontrolpanel.dll

add_rc_deps(firewallcontrolpanel.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1801.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1802.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1803.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1804.bmp)

add_library(firewallcontrolpanel MODULE
    firewallcontrolpanel.rc)

set_target_properties(firewallcontrolpanel PROPERTIES LINKER_LANGUAGE C)
set_module_type(firewallcontrolpanel win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(firewallcontrolpanel xdk)
add_cd_file(TARGET firewallcontrolpanel DESTINATION reactos/system32 FOR all)
