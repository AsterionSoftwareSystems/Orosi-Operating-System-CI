# PROJECT:     LiberNT ngccredprov.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for ngccredprov.dll

add_library(ngccredprov MODULE
    ngccredprov.rc)

set_target_properties(ngccredprov PROPERTIES LINKER_LANGUAGE C)
set_module_type(ngccredprov win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(ngccredprov xdk)
add_cd_file(TARGET ngccredprov DESTINATION reactos/system32 FOR all)
