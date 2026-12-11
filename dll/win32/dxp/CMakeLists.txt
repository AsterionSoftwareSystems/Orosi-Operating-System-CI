# PROJECT:     LiberNT dxp.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for dxp.dll

add_library(dxp MODULE
    dxp.rc)

set_target_properties(dxp PROPERTIES LINKER_LANGUAGE C)
set_module_type(dxp win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(dxp xdk)
add_cd_file(TARGET dxp DESTINATION reactos/system32 FOR all)
