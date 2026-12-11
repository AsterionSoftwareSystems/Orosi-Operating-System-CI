# PROJECT:     LiberNT shwebsvc.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for shwebsvc.dll

add_library(shwebsvc MODULE
    shwebsvc.rc)

set_target_properties(shwebsvc PROPERTIES LINKER_LANGUAGE C)
set_module_type(shwebsvc win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(shwebsvc xdk)
add_cd_file(TARGET shwebsvc DESTINATION reactos/system32 FOR all)
