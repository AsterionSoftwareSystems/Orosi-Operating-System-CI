# PROJECT:     LiberNT scrptadm.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for scrptadm.dll

add_library(scrptadm MODULE
    scrptadm.rc)

set_target_properties(scrptadm PROPERTIES LINKER_LANGUAGE C)
set_module_type(scrptadm win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(scrptadm xdk)
add_cd_file(TARGET scrptadm DESTINATION reactos/system32 FOR all)
