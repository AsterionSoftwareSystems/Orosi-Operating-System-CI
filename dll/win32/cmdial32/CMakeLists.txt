# PROJECT:     LiberNT cmdial32.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for cmdial32.dll

add_library(cmdial32 MODULE
    cmdial32.rc)

set_target_properties(cmdial32 PROPERTIES LINKER_LANGUAGE C)
set_module_type(cmdial32 win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(cmdial32 xdk)
add_cd_file(TARGET cmdial32 DESTINATION reactos/system32 FOR all)
