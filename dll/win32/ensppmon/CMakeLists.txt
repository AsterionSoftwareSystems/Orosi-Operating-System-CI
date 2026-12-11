# PROJECT:     LiberNT ensppmon.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for ensppmon.dll

add_library(ensppmon MODULE
    ensppmon.rc)

set_target_properties(ensppmon PROPERTIES LINKER_LANGUAGE C)
set_module_type(ensppmon win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(ensppmon xdk)
add_cd_file(TARGET ensppmon DESTINATION reactos/system32 FOR all)
