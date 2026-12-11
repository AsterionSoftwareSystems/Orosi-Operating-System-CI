# PROJECT:     LiberNT fde.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for fde.dll

add_library(fde MODULE
    fde.rc)

set_target_properties(fde PROPERTIES LINKER_LANGUAGE C)
set_module_type(fde win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(fde xdk)
add_cd_file(TARGET fde DESTINATION reactos/system32 FOR all)
