# PROJECT:     LiberNT uiribbonres.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for uiribbonres.dll

add_library(uiribbonres MODULE
    uiribbonres.rc)

set_target_properties(uiribbonres PROPERTIES LINKER_LANGUAGE C)
set_module_type(uiribbonres win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(uiribbonres xdk)
add_cd_file(TARGET uiribbonres DESTINATION reactos/system32 FOR all)
