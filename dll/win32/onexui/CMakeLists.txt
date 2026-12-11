# PROJECT:     LiberNT onexui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for onexui.dll

add_library(onexui MODULE
    onexui.rc)

set_target_properties(onexui PROPERTIES LINKER_LANGUAGE C)
set_module_type(onexui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(onexui xdk)
add_cd_file(TARGET onexui DESTINATION reactos/system32 FOR all)
