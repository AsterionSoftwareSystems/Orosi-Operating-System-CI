# PROJECT:     LiberNT appverifui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for appverifui.dll

add_library(appverifui MODULE
    appverifui.rc)

set_target_properties(appverifui PROPERTIES LINKER_LANGUAGE C)
set_module_type(appverifui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(appverifui xdk)
add_cd_file(TARGET appverifui DESTINATION reactos/system32 FOR all)
