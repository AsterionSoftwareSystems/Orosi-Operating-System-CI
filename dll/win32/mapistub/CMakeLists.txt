# PROJECT:     LiberNT mapistub.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for mapistub.dll

add_library(mapistub MODULE
    mapistub.rc)

set_target_properties(mapistub PROPERTIES LINKER_LANGUAGE C)
set_module_type(mapistub win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(mapistub xdk)
add_cd_file(TARGET mapistub DESTINATION reactos/system32 FOR all)
