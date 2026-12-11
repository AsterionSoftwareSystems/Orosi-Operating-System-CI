# PROJECT:     LiberNT els.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for els.dll

add_library(els MODULE
    els.rc)

set_target_properties(els PROPERTIES LINKER_LANGUAGE C)
set_module_type(els win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(els xdk)
add_cd_file(TARGET els DESTINATION reactos/system32 FOR all)
