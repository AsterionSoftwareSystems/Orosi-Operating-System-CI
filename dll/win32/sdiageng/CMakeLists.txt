# PROJECT:     LiberNT sdiageng.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for sdiageng.dll

add_library(sdiageng MODULE
    sdiageng.rc)

set_target_properties(sdiageng PROPERTIES LINKER_LANGUAGE C)
set_module_type(sdiageng win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(sdiageng xdk)
add_cd_file(TARGET sdiageng DESTINATION reactos/system32 FOR all)
