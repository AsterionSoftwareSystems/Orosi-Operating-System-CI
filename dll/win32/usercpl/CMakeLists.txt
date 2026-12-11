# PROJECT:     LiberNT usercpl.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for usercpl.dll

add_library(usercpl MODULE
    usercpl.rc)

set_target_properties(usercpl PROPERTIES LINKER_LANGUAGE C)
set_module_type(usercpl win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(usercpl xdk)
add_cd_file(TARGET usercpl DESTINATION reactos/system32 FOR all)
