# PROJECT:     Orosi srmshell.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for srmshell.dll

add_rc_deps(srmshell.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/102.bmp)

add_library(srmshell MODULE
    srmshell.rc)

set_target_properties(srmshell PROPERTIES LINKER_LANGUAGE C)
set_module_type(srmshell win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(srmshell xdk)
add_cd_file(TARGET srmshell DESTINATION reactos/system32 FOR all)
