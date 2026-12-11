# PROJECT:     LiberNT apds.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for apds.dll

add_library(apds MODULE
    apds.rc)

set_target_properties(apds PROPERTIES LINKER_LANGUAGE C)
set_module_type(apds win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(apds xdk)
add_cd_file(TARGET apds DESTINATION reactos/system32 FOR all)
