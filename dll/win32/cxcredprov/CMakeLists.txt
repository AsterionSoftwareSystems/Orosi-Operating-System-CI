# PROJECT:     LiberNT cxcredprov.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for cxcredprov.dll

add_library(cxcredprov MODULE
    cxcredprov.rc)

set_target_properties(cxcredprov PROPERTIES LINKER_LANGUAGE C)
set_module_type(cxcredprov win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(cxcredprov xdk)
add_cd_file(TARGET cxcredprov DESTINATION reactos/system32 FOR all)
