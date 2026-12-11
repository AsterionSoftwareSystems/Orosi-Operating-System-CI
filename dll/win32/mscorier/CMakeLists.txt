# PROJECT:     LiberNT mscorier.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for mscorier.dll

add_library(mscorier MODULE
    mscorier.rc)

set_target_properties(mscorier PROPERTIES LINKER_LANGUAGE C)
set_module_type(mscorier win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(mscorier xdk)
add_cd_file(TARGET mscorier DESTINATION reactos/system32 FOR all)
