# PROJECT:     LiberNT actioncentercpl.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for actioncentercpl.dll

add_rc_deps(actioncentercpl.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1.ico)

add_library(actioncentercpl MODULE
    actioncentercpl.rc)

set_target_properties(actioncentercpl PROPERTIES LINKER_LANGUAGE C)
set_module_type(actioncentercpl win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(actioncentercpl xdk)
add_cd_file(TARGET actioncentercpl DESTINATION reactos/system32 FOR all)
