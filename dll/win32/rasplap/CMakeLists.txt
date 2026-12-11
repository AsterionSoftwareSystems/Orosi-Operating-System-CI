# PROJECT:     LiberNT rasplap.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for rasplap.dll

add_library(rasplap MODULE
    rasplap.rc)

set_target_properties(rasplap PROPERTIES LINKER_LANGUAGE C)
set_module_type(rasplap win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(rasplap xdk)
add_cd_file(TARGET rasplap DESTINATION reactos/system32 FOR all)
