# PROJECT:     Orosi powercpl.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for powercpl.dll

add_rc_deps(powercpl.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/504.bmp)

add_library(powercpl MODULE
    powercpl.rc)

set_target_properties(powercpl PROPERTIES LINKER_LANGUAGE C)
set_module_type(powercpl win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(powercpl xdk)
add_cd_file(TARGET powercpl DESTINATION reactos/system32 FOR all)
