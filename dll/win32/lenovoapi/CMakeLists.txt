# PROJECT:     LiberNT lenovoapi.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for lenovoapi.dll

add_library(lenovoapi MODULE
    lenovoapi.rc)

set_target_properties(lenovoapi PROPERTIES LINKER_LANGUAGE C)
set_module_type(lenovoapi win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(lenovoapi xdk)
add_cd_file(TARGET lenovoapi DESTINATION reactos/system32 FOR all)
