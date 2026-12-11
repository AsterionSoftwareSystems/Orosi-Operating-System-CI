# PROJECT:     LiberNT wiaaut.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for wiaaut.dll

add_library(wiaaut MODULE
    wiaaut.rc)

set_target_properties(wiaaut PROPERTIES LINKER_LANGUAGE C)
set_module_type(wiaaut win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(wiaaut xdk)
add_cd_file(TARGET wiaaut DESTINATION reactos/system32 FOR all)
