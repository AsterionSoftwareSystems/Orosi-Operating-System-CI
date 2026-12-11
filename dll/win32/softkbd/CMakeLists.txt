# PROJECT:     LiberNT softkbd.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for softkbd.dll

add_library(softkbd MODULE
    softkbd.rc)

set_target_properties(softkbd PROPERTIES LINKER_LANGUAGE C)
set_module_type(softkbd win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(softkbd xdk)
add_cd_file(TARGET softkbd DESTINATION reactos/system32 FOR all)
