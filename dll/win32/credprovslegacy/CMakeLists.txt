# PROJECT:     LiberNT credprovslegacy.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for credprovslegacy.dll

add_library(credprovslegacy MODULE
    credprovslegacy.rc)

set_target_properties(credprovslegacy PROPERTIES LINKER_LANGUAGE C)
set_module_type(credprovslegacy win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(credprovslegacy xdk)
add_cd_file(TARGET credprovslegacy DESTINATION reactos/system32 FOR all)
